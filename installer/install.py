#!/usr/bin/env python3
"""Builds and installs the game from its owner's disc. Setup.exe runs this; it also works by itself:

    python install.py --kit <kit> --iso <disc image> --to <folder> [--obb <remaster .obb>] [--servers <servers.txt>] [--jobs n]

An update needs no --iso: the disc is already unpacked in the folder. Nor --obb: its pictures are kept in the folder
"remaster", and the sharper textures are made from them again whenever they would come out different.
With --only-textures nothing else is done.

Lines that begin with "@" are for the program in front:  @step <number> <of> <title>   @part <0..100>   @fail <reason>   @done <exe>
"""
import argparse, hashlib, json, os, pathlib, re, shutil, struct, subprocess, sys, threading, time, zipfile
from concurrent.futures import ThreadPoolExecutor, as_completed

HERE = pathlib.Path(__file__).resolve().parent
DISCS = {"GCCP01": "", "GCCE01": "usa", "GCCJGC": "japan"}   # and the folder of the kit with what is different for it
NEEDED = 6_000_000_000                                      # bytes free: the unpacked disc and room to compile in
QUIET = {"creationflags": 0x08000000} if os.name == "nt" else {}

GAME, OLD = "FFCCOnline.exe", "WiiCompiled.exe"            # the second is what it was called up to 0.2.0

class Stop(Exception): pass

def say(*words): print(*words, flush=True)

class Steps:
    def __init__(self, titles): self.titles, self.at = titles, 0
    def next(self): self.at += 1; say("@step", self.at, len(self.titles), self.titles[self.at - 1]); self.shown = -1; self.part(0)
    def part(self, share):
        p = max(0, min(100, int(share * 100)))
        if p != self.shown: self.shown = p; say("@part", p)

def disc_id(iso):
    with open(iso, "rb") as f: head = f.read(0x20)
    if len(head) < 0x20 or head[0x1C:0x20] != b"\xC2\x33\x9F\x3D": return None
    return head[:6].decode("ascii", "replace")

def check_disc(iso):
    if not iso.is_file(): raise Stop("The disc image was not found: %s" % iso)
    name = disc_id(iso)
    if name in DISCS: return
    if name is None:
        raise Stop("This is not a plain GameCube disc image. Compressed images (RVZ, GCZ, CISO, NKit) must be converted to ISO first, for example with Dolphin.")
    raise Stop("This is the disc of another game (%s)." % name)

def running(exe):
    """Windows lets nobody write to a program that is running."""
    if not exe.exists(): return False
    try:
        with open(exe, "r+b"): return False
    except PermissionError: return True

def busy(folder): return any(running(folder / n) for n in (GAME, OLD))

def run(cmd, log, on_line=None, **kw):
    log.write("\n> %s\n" % " ".join(map(str, cmd))); log.flush()
    p = subprocess.Popen([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf8", errors="replace", **QUIET, **kw)
    for line in p.stdout:
        log.write(line)
        if on_line: on_line(line)
    if p.wait(): raise Stop("A step failed (%s). The log has the details." % pathlib.Path(str(cmd[0])).stem)

def translate(kit, work, steps, log, jobs):
    env = {**os.environ, "DOTNET_ROOT": str(kit / "dotnet"), "DOTNET_CLI_TELEMETRY_OPTOUT": "1", "DOTNET_NOLOGO": "1", "DOTNET_MULTILEVEL_LOOKUP": "0"}
    tool = [kit / "dotnet/dotnet.exe", kit / "translator/Translator.Cli.dll"]
    project = ["--project", "projects/ffcc/recomp.yml"]
    go = lambda *a: run([*tool, *a], log, cwd=work, env=env)
    go("translate-recursive", "0x80003154", *project, "--threads", jobs, "--output-metadata", "generated/base_translation_output.json", "--prune-stale"); steps.part(.7)
    go("generate-data-init", *project); steps.part(.8)
    go("emit-build-shards", *project, "--out", "generated/build_shards")

def sources(work):
    """The files to compile, by the list the translator leaves for cmake."""
    text = (work / "generated/build_shards/shards.cmake").read_text(encoding="utf8")
    lists = {m[1]: re.findall(r'"([^"]+)"', m[2]) for m in re.finditer(r'set\((\w+)((?:\s+"[^"]*")*)\s*\)', text)}      # a folder may have brackets in its name
    game = lists["MKW_BASE_COMMON_SHARDS"] + lists.get("MKW_BASE_PORTABLE_SENSITIVE_SHARDS", [])
    if not game or not lists.get("MKW_BASE_REGISTRATION_SOURCES"): raise Stop("The translator left no list of files.")
    rest = lists["MKW_BASE_REGISTRATION_SOURCES"] + [str(work / "generated" / n) for n in ("data_sections_init.cpp", "guest_symbol_table.cpp", "data_sections_init_blobs.S")]
    return game, rest

def compile_all(kit, region, work, steps, log, jobs):
    facts = json.loads((kit / "kit.json").read_text(encoding="utf8"))
    if region: facts.update(facts["regions"][region])
    def pick(name): return kit / region / name if region and (kit / region / name).is_file() else kit / name
    clang, obj = kit / "clang/bin/clang++.exe", work / "obj"
    obj.mkdir(exist_ok=True)
    places = ["-I%s" % (kit / part / d) for part in ((region, "") if region else ("",)) for d in facts["includes"]] + ["-I%s" % work]
    header = obj / "game.h"; header.write_text('#include "mkw_pch.h"\n')
    run([clang, *facts["translated"], *places, "-x", "c++-header", header, "-o", obj / "game.h.pch"], log)
    game, rest = sources(work)
    todo = [(s, [*facts["translated"], *places, "-include-pch", obj / "game.h.pch"]) for s in game]
    todo += [(s, (["-march=x86-64-v3"] if s.endswith(".S") else [*facts["product"], *places])) for s in rest]
    todo.sort(key=lambda t: -os.path.getsize(t[0]))         # the long ones first
    objects, total, done, lock, broken = [], sum(os.path.getsize(s) + 20000 for s, _ in todo), 0, threading.Lock(), threading.Event()
    def one(i, source, flags):
        if broken.is_set(): return
        out = obj / ("%03d.o" % i)
        r = subprocess.run([str(x) for x in [clang, *flags, "-c", source, "-o", out]], capture_output=True, text=True, errors="replace", **QUIET)
        if r.returncode:
            broken.set()
            with lock: log.write("\n%s\n%s\n" % (source, r.stderr))
            raise Stop("Compiling failed. The log has the details.")
        return out, os.path.getsize(source) + 20000
    with ThreadPoolExecutor(jobs) as pool:
        for f in as_completed([pool.submit(one, i, s, fl) for i, (s, fl) in enumerate(todo)]):
            if f.result(): objects.append(f.result()[0]); done += f.result()[1]; steps.part(.95 * done / total)
    order = sorted(objects)
    quote = lambda p: '"%s"' % str(p).replace("\\", "/")
    ours = [w if w.startswith("-") else quote(pick(w)) for w in facts["link"]]
    first = [w for w in ours if w.endswith('.obj"')]
    (obj / "link.rsp").write_text("\n".join([*first, *map(quote, order), *[w for w in ours if w not in first]]), encoding="utf8")
    exe = work / GAME
    run([clang, *facts["link_flags"], "@%s" % (obj / "link.rsp"), "-o", exe.name], log, cwd=work)      # by its name only: the linker stumbles over a % in the folder
    return exe

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("--kit", "--to"): ap.add_argument(n, type=pathlib.Path, required=True)
    ap.add_argument("--iso", type=pathlib.Path); ap.add_argument("--obb", type=pathlib.Path); ap.add_argument("--servers", type=pathlib.Path)
    ap.add_argument("--jobs", type=int, default=0); ap.add_argument("--only-textures", action="store_true")
    a = ap.parse_args()
    kit, to = a.kit.resolve(), a.to.resolve()
    work, log = to / "setup.tmp", None
    try:
        want = {re.search(r"sha256:\s*([0-9a-f]{64})", (kit / r / "src/projects/ffcc/recomp.yml").read_text(encoding="utf8"))[1]: r for r in DISCS.values()}
        version = lambda d: want.get(hashlib.sha256((d / "sys/main.dol").read_bytes()).hexdigest()) if (d / "sys/main.dol").is_file() else None
        boot = to / "game/sys/boot.bin"
        unpack = version(to / "game") is None or bool(a.iso and boot.is_file() and disc_id(a.iso) != boot.read_bytes()[:6].decode("ascii", "replace"))      # none there, or another version than the one given now
        if unpack:
            if not a.iso or a.only_textures: raise Stop("Please choose your disc image first.")
            check_disc(a.iso)
        if busy(to): raise Stop("The game is still running. Please close it first.")
        if a.obb and not a.obb.is_file(): raise Stop("The remaster's data file was not found: %s" % a.obb)
        ours = {"setup.kit", "setup.tmp", "setup.log", "game", "game.unpacking", "UserData", "remaster"}
        if unpack and to.exists() and not any((to / n).exists() for n in (GAME, OLD, "setup.log")) and any(f.name not in ours for f in to.iterdir()):
            raise Stop("The folder %s has other files in it. Please choose an empty or a new one." % to)
        to.mkdir(parents=True, exist_ok=True)
        copy = bool(a.obb) and not kept(to, a.obb)
        make = copy or (to / PICTURES).is_file() and (unpack or made(to) != wanted(to))
        free = shutil.disk_usage(to).free
        need = (0 if a.only_textures else NEEDED - (0 if unpack else 2_000_000_000)) + (3_000_000_000 if copy else 0)
        if free < need: raise Stop("There is not enough room on this drive: about %d GB are needed, %.1f are free." % (need // 10**9, free / 1e9))
        if work.exists(): shutil.rmtree(work)
        log = open(to / "setup.log", "w", encoding="utf8", errors="replace")
        jobs = a.jobs or max(1, min(os.cpu_count() or 4, memory_gb() * 2 // 3 or 1))
        log.write("kit %s, %d at a time\n" % (json.loads((kit / "kit.json").read_text())["version"], jobs))
        steps = Steps(([] if a.only_textures else ["Unpacking your disc", "Translating the game", "Compiling the game", "Putting it in place"])
                      + ["Keeping the remaster's pictures"] * copy + ["Making the sharper textures"] * make)
        def sharper():
            try:
                if copy: steps.next(); keep_pictures(to, a.obb, steps)
                if make: steps.next(); textures(to, steps, log, jobs)
            except (Stop, OSError) as e: say("@note The game is installed, but the sharper textures could not be made: %s" % e)
        if a.only_textures:
            sharper(); say("@done", to / GAME)
            return 0

        steps.next()
        project = work / "projects/ffcc"
        shutil.copytree(kit / "src", work)
        game = to / "game"
        if unpack:
            part = to / "game.unpacking"
            shutil.rmtree(part, ignore_errors=True)
            size, stop = a.iso.stat().st_size, threading.Event()
            def watch():
                while not stop.wait(.5): steps.part(sum(f.stat().st_size for f in part.rglob("*") if f.is_file()) / size if part.exists() else 0)
            t = threading.Thread(target=watch, daemon=True); t.start()
            damaged = "The disc image could not be read to its end. It is damaged or incomplete; please make it again."
            try: run([sys.executable, HERE / "extract_disc.py", a.iso, part], log)
            except Stop: raise Stop(damaged)
            finally: stop.set(); t.join()
            if version(part) is None: raise Stop("The program on this disc is not one of the known ones. The image may be damaged or changed.")
            if game.exists(): shutil.rmtree(game)
            part.rename(game)
        region = version(game)
        if region: shutil.copytree(kit / region / "src", work, dirs_exist_ok=True)
        shutil.copy2(game / "sys/main.dol", project / "main.dol")

        steps.next(); translate(kit, work, steps, log, jobs)
        steps.next(); exe = compile_all(kit, region, work, steps, log, jobs)

        if busy(to):                                            # started again meanwhile
            say("@step", steps.at + 1, len(steps.titles), "Please close the game to finish")
            for _ in range(1200):
                time.sleep(.5)
                if not busy(to): break
            else: raise Stop("The game was still running. Please close it and start the setup again.")
        steps.next()
        own = to / "servers.txt"
        keep = own.read_bytes() if own.exists() and not a.servers else None      # an update leaves the list alone
        for f in (kit / "app").iterdir():
            if f.is_dir(): shutil.copytree(f, to / f.name, dirs_exist_ok=True)
            else: shutil.copy2(f, to / f.name)
        if a.servers: shutil.copyfile(a.servers, own)
        elif keep is not None: own.write_bytes(keep)
        shutil.copytree(kit / "licenses", to / "licenses", dirs_exist_ok=True)
        if not (to / "portable.txt").exists(): (to / "portable.txt").write_text("Everything the game saves is kept in the UserData folder here.\n")
        (to / "UserData").mkdir(exist_ok=True)
        shutil.move(str(exe), str(to / GAME))
        (to / OLD).unlink(missing_ok=True)

        sharper()
        say("@done", to / GAME)
        return 0
    except Stop as e: say("@fail", e); return 1
    except PermissionError as e: say("@fail", "Windows did not allow access to %s. Is the game still running?" % e.filename); return 1
    except OSError as e: say("@fail", str(e)); return 1
    finally:
        if log: log.close()
        shutil.rmtree(work, ignore_errors=True)

# What the .obb has in pictures, as a zip with the same names in it. The sound, movements and scripts, a third of it, are left out.
PICTURES, SOURCE, MADE = "remaster/pictures.zip", "remaster/source.txt", "remaster/made.txt"

def about(obb): return "%d %d" % (obb.stat().st_size, obb.stat().st_mtime_ns // 1000)
def text(file): return file.read_text(encoding="utf8") if file.is_file() else ""
def kept(to, obb): return (to / PICTURES).is_file() and text(to / SOURCE) == about(obb)

def wanted(to):
    """What the textures depend on: the tool, the disc and the remaster."""
    h = hashlib.sha256((to / "game/sys/main.dol").read_bytes())
    for f in sorted([HERE / "remaster_textures.py", *(HERE / "remaster").rglob("*.*")]):
        if f.suffix in (".py", ".json"): h.update(f.relative_to(HERE).as_posix().encode() + f.read_bytes())
    return "%s %s" % (h.hexdigest(), text(to / SOURCE))

def pack(to): return sum(1 for _ in (to / "UserData/texture_replacements").rglob("*.dds"))

def made(to):
    """The same of the textures that are there, or nothing if some of them are gone."""
    count, _, what = text(to / MADE).partition(" ")
    return what if count.isdigit() and pack(to) >= int(count) else ""

def areas():
    sys.path.insert(0, str(HERE))
    from remaster_textures import AREAS
    return AREAS

def keep_pictures(to, obb, steps):
    folder, part = (to / PICTURES).parent, to / (PICTURES + ".part")
    first = not (to / PICTURES).is_file()
    folder.mkdir(exist_ok=True)
    try:
        with zipfile.ZipFile(obb) as old, zipfile.ZipFile(part, "w") as new:
            names = set(old.namelist())
            if not all("assets/Android/" + b in names for area in areas().values() for b in area.get("bundles", ())):
                raise Stop("%s is not the remaster's data file. It should be the large .obb file of the Android version (its name starts with \"main.\")." % obb)
            todo = [i for i in old.infolist() if i.filename.startswith(("assets/Android/", "assets/bin/Data/")) and not i.filename.endswith(("_anim", "/"))]
            size, done = sum(i.file_size for i in todo) or 1, 0
            for i in todo:
                new.writestr(zipfile.ZipInfo(i.filename), old.read(i), i.compress_type, 1)
                done += i.file_size; steps.part(done / size)
        (to / SOURCE).unlink(missing_ok=True)
        os.replace(part, to / PICTURES)
        (to / SOURCE).write_text(about(obb), encoding="utf8")
    except (zipfile.BadZipFile, zipfile.LargeZipFile, EOFError): raise Stop("%s is not a usable .obb file: it is damaged, incomplete or something else." % obb)
    finally:
        part.unlink(missing_ok=True)
        if not any(folder.iterdir()): folder.rmdir()
    if first: switch_on(to / "UserData/Config.toml")

def switch_on(config):
    """Whoever gives the .obb wants to see it. After that the game's own menu decides."""
    if config.is_file():
        old = config.read_bytes()
        new = re.sub(rb"(?m)^(\s*texture_replacements\s*=\s*)false\b", rb"\1true", old)
        if new != old: config.write_bytes(new)

def textures(to, steps, log, jobs):
    """Every level by itself, several at a time; each takes 1 to 2 GB."""
    obb, game, user = to / PICTURES, to / "game", to / "UserData"
    (to / MADE).unlink(missing_ok=True)
    AREAS = areas()
    names = sorted(AREAS, key=lambda n: not AREAS[n]["season"])                # the ones with two looks first
    shares, lock = dict.fromkeys(names, 0.0), threading.Lock()
    at_once = max(1, min(8, jobs // 2, memory_gb() // 3))
    def one(area):
        p = subprocess.Popen([sys.executable, "-u", str(HERE / "remaster_textures.py"), str(obb), str(game), str(user), "--area", area,
                              "--progress", "--threads", str(max(1, jobs // at_once))],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf8", errors="replace", **QUIET)
        said = []
        for line in p.stdout:
            if line.startswith("@part "):
                with lock: shares[area] = float(line[6:]); steps.part(sum(shares.values()) / len(names))
            else: said.append(line)
        code = p.wait()
        with lock:
            log.write("\n" + "".join(said)); log.flush(); shares[area] = 1.0; steps.part(sum(shares.values()) / len(names))
            if code: wrong.append(said[-1].strip() if said else "")
    wrong = []
    with ThreadPoolExecutor(at_once) as pool: list(pool.map(one, names))
    if wrong: raise Stop("%s%s" % (wrong[0], " (and %d more levels, see setup.log)" % (len(wrong) - 1) if len(wrong) > 1 else ""))
    (to / MADE).write_text("%d %s" % (pack(to), wanted(to)), encoding="utf8")

def memory_gb():
    if os.name != "nt": return 16
    import ctypes
    class M(ctypes.Structure): _fields_ = [("n", ctypes.c_uint32), ("load", ctypes.c_uint32)] + [(k, ctypes.c_uint64) for k in "abcdefg"]
    m = M(); m.n = ctypes.sizeof(M); ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return int(m.a / 2**30 + .5)

if __name__ == "__main__":
    sys.exit(main())
