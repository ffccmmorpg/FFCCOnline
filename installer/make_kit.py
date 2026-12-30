#!/usr/bin/env python3
"""Puts the installer's kit together: everything a player's PC needs to build the game from its owner's disc.

    python installer/make_kit.py <build dir> <out dir> --toolchain <llvm-mingw> --dotnet <.NET folder> [--region usa=<tree>,<build dir>]...

<build dir> is configured with -DFFCC_KIT=ON; what is missing in it is compiled first. The kit has our own code compiled,
the translator, the compiler and the texture tool. --region adds what is different for the disc of another region: its source
tree (scripts/ffcc/region_tree.py) and where that is configured, also with -DFFCC_KIT=ON. There is nothing from the game in it, and check_kit.py makes sure.

    app/        goes beside the game as it is          lib/        our objects and libraries
    src/        what the translator reads              include/    headers for the translated code
    clang/      the compiler, for x86-64 only          dotnet/, translator/, python/, tools/
    kit.json    how to compile and link                licenses/
    usa/, japan/   src/, include/ and lib/ again, only with the files that are different there
"""
import argparse, importlib.metadata, json, os, pathlib, re, shlex, shutil, subprocess, sys, sysconfig

REPO = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts/ffcc"))
import package                                              # finds the Microsoft runtime files

def copy(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)

def run(cmd, **kw): return subprocess.run([str(c) for c in cmd], check=True, text=True, capture_output=True, **kw).stdout

class Edge:
    """How ninja would link the game: its objects, libraries and the files that go beside it."""
    def __init__(self, build, name="FFCCOnline.exe"):
        text = (build / "build.ninja").read_text(encoding="utf8").replace("$\n", "")
        head, _, rest = text[text.index("\nbuild %s:" % name) + 1:].partition("\n")
        plain = lambda s: s.replace("$:", ":").replace("$ ", "\0")
        inputs = plain(head).split(":", 1)[1].split("||")[0].split("|")
        words = lambda s: [w.replace("\0", " ") for w in s.split()]
        self.objects = words(inputs[0])[1:]                 # the first is the rule
        self.needs = words(inputs[1]) if len(inputs) > 1 else []
        self.vars = {}
        for line in rest.splitlines():
            if not line.startswith("  "): break
            key, _, value = line.strip().partition(" = ")
            self.vars[key] = plain(value).replace("\0", " ")

def flags_of(build, source):
    """The compiler's options for one source file, without places and output."""
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf8"))
    entry = next(c for c in commands if c["file"].replace("\\", "/").endswith(source))
    words, out, skip = shlex.split(re.sub(r'\\(?!")', "/", entry["command"]))[1:], [], 0
    for i, w in enumerate(words):
        if skip: skip -= 1; continue
        if w in ("-o", "-c", "-MT", "-MF", "-isystem", "-I", "-Xclang"): skip = 1; continue
        if w.startswith("-I") or w in ("-MD", "-Winvalid-pch"): continue
        out.append(w)
    return out

def own_flags(build):
    """The compiler's options for the translated code, and for the generated files beside it."""
    return flags_of(build, "cmake/kit_empty.cpp"), flags_of(build, "product/base_product.cpp")

def region(name, tree, build, base, edge, out, jobs):
    """Compiles our code for another region and keeps what came out differently; returns its lines for kit.json."""
    subprocess.check_call(["cmake", str(build), "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"], stdout=subprocess.DEVNULL)
    other = Edge(build)
    if len(other.objects) != len(edge.objects): sys.exit("%s is not configured like the first build" % build)
    print("compiling our own code for %s ..." % name, flush=True)
    done = subprocess.run(["ninja", "-C", str(build), "-j", jobs, *other.objects], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf8", errors="replace")
    if done.returncode: sys.exit(done.stdout[-6000:] + "\ncompiling failed")
    full = lambda b, p: pathlib.Path(p) if pathlib.Path(p).is_absolute() else b / p
    differs = lambda a, b: not b.is_file() or a.read_bytes() != b.read_bytes()
    for i, (theirs, ours) in enumerate(zip(other.objects, edge.objects)):
        if pathlib.Path(theirs).name != pathlib.Path(ours).name: sys.exit("%s: %s in the place of %s" % (name, theirs, ours))
        if differs(full(build, theirs), full(base, ours)): copy(full(build, theirs), out / name / edge.kept[i])
    for f in (tree / "runtime/src").rglob("*"):
        rel = f.relative_to(tree)
        if f.is_file() and differs(f, out / "src" / rel): copy(f, out / name / "src" / rel)
    for n in ("recomp.yml", "MAP.txt"): copy(tree / "projects/ffcc" / n, out / name / "src/projects/ffcc" / n)
    for place, root in (("include/runtime", "runtime/include"), ("include/src", "runtime/src")):
        for f in (out / place).rglob("*"):
            if f.is_file() and differs(tree / root / f.relative_to(out / place), f): copy(tree / root / f.relative_to(out / place), out / name / place / f.relative_to(out / place))
    translated, product = own_flags(build)
    return {"translated": translated, "product": product}

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("build", "out"): ap.add_argument(n, type=pathlib.Path)
    for n in ("--toolchain", "--dotnet"): ap.add_argument(n, type=pathlib.Path, required=True)
    ap.add_argument("--jobs", default=str(os.cpu_count())); ap.add_argument("--region", action="append", default=[])
    a = ap.parse_args()
    build, out, tc = a.build.resolve(), a.out.resolve(), a.toolchain.resolve()
    if out.exists() and any(out.iterdir()): sys.exit("the output folder is not empty: %s" % out)

    subprocess.check_call(["cmake", str(build), "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"], stdout=subprocess.DEVNULL)
    edge = Edge(build)
    print("compiling our own code ...", flush=True)
    ours = [n for n in edge.objects + edge.needs if not pathlib.Path(n).is_absolute() or str(pathlib.Path(n)).lower().startswith(str(build).lower())]
    done = subprocess.run(["ninja", "-C", str(build), "-j", a.jobs, *ours], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf8", errors="replace")
    if done.returncode: sys.exit(done.stdout[-6000:] + "\ncompiling failed")

    # ---- our objects and libraries, by short names
    link, names = [], set()
    def take(path):
        src = (build / path).resolve() if not pathlib.Path(path).is_absolute() else pathlib.Path(path)
        name, n = src.name, 1
        while name.lower() in names: n += 1; name = "%s_%d%s" % (src.stem, n, src.suffix)
        names.add(name.lower())
        copy(src, out / "lib" / name)
        link.append("lib/" + name)
    for o in edge.objects: take(o)
    edge.kept = list(link)
    system = []
    for w in shlex.split(edge.vars["LINK_LIBRARIES"].replace("\\", "/")):
        if w.startswith("-"): link.append(w); system.append(w)
        elif not w.endswith("libmkw_base_shared.a"): take(w)
    # ---- beside the game
    app = out / "app"; app.mkdir(parents=True)
    post = edge.vars["POST_BUILD"].replace("\\", "/")
    for part in post.split(" && "):
        m = re.search(r"-E (copy_if_different|copy_directory) (.*?)\"?$", part)
        if not m: continue
        words = shlex.split(m[2])
        for src in words[:-1]:
            if m[1] == "copy_directory": shutil.copytree(src, app / pathlib.Path(words[-1]).name)
            else: copy(src, app / (pathlib.Path(words[-1]).name if len(words) == 2 and pathlib.Path(words[-1]).suffix else pathlib.Path(src).name))
    if lost := package.complete(app): sys.exit("missing libraries: " + ", ".join(sorted(lost)))
    for n in package.PAPERS: copy(REPO / n, app / n)

    # ---- the compiler, with only the headers and system libraries the translated code uses
    tools = ["clang++.exe", "ld.lld.exe", *[f.name for f in (tc / "bin").glob("clang-[0-9]*.exe")]]      # the first only starts the numbered one
    for n in tools: copy(tc / "bin" / n, out / "clang/bin" / n)
    for f in [*(tc / "bin").glob("x86_64*.cfg"), tc / "bin/mingw32-common.cfg"]: copy(f, out / "clang/bin" / f.name)
    todo = [out / "clang/bin" / n for n in tools]
    while todo:
        for name in package.imports(todo.pop()):
            if (tc / "bin" / name).exists() and not (out / "clang/bin" / name).exists():
                copy(tc / "bin" / name, out / "clang/bin" / name); todo.append(out / "clang/bin" / name)
    clang = tc / "bin/clang++.exe"
    probe = out / "probe.cpp"
    probe.write_text("".join('#include %s\n' % h for h in ('"mkw_pch.h"', '"abi_bridge.h"', '"ppc_runtime.h"', '"memory.h"', '"recomp_mod_loader.h"',
                     "<cstdint>", "<cstddef>", "<cstring>", "<cstdlib>", "<iterator>", "<iostream>")))
    roots = {"runtime/include": "include/runtime", "runtime/src": "include/src", "aurora-main/include": "include/aurora"}
    translated, product = own_flags(build)
    seen = set()
    for flags in (translated, product):
        deps = run([clang, *flags, *["-I%s" % (REPO / r) for r in roots], "-M", probe]).replace("\\\n", " ").replace("\\ ", "\0")
        seen |= {pathlib.Path(w.replace("\0", " ")).resolve() for w in deps.split()[1:]}
    for f in seen - {probe.resolve()}:
        if f.is_relative_to(tc): copy(f, out / "clang" / f.relative_to(tc)); continue
        root = next(r for r in roots if f.is_relative_to((REPO / r).resolve()))
        copy(f, out / roots[root] / f.relative_to((REPO / root).resolve()))
    probe.unlink()
    line = shlex.split(subprocess.run([str(clang), "-###", "-mwindows", "x.o", *system, "-o", "x.exe"], text=True, capture_output=True).stderr.splitlines()[-1].replace("\\\\", "/"))
    folders = [pathlib.Path(w[2:]) for w in line if w.startswith("-L")]
    for w in line:
        if w.startswith("-l"):
            hit = next((d / n for d in folders for n in ("lib%s.dll.a" % w[2:], "lib%s.a" % w[2:]) if (d / n).exists()), None)
            if not hit: sys.exit("system library not found: " + w)
        elif w.endswith((".o", ".a")) and w != "x.o": hit = pathlib.Path(w)
        else: continue
        copy(hit.resolve(), out / "clang" / hit.resolve().relative_to(tc))
    # The compiler finds its own folders by these being there.
    for d in folders: (out / "clang" / d.resolve().relative_to(tc)).mkdir(parents=True, exist_ok=True) if d.exists() and d.resolve().is_relative_to(tc) else None

    # ---- the translator and what it reads
    subprocess.check_call(["dotnet", "publish", str(REPO / "translator/src/Translator.Cli/Translator.Cli.csproj"), "-c", "Release", "-o", str(out / "translator"),
                           "-p:DebugType=none", "-p:SatelliteResourceLanguages=en", "--nologo", "-v", "q"])
    dn = a.dotnet.resolve()
    copy(dn / "dotnet.exe", out / "dotnet/dotnet.exe")
    for n in ("LICENSE.txt", "ThirdPartyNotices.txt"):
        if (dn / n).exists(): copy(dn / n, out / "dotnet" / n)
    newest = lambda p: max((d for d in p.iterdir() if d.name.startswith("8.")), key=lambda d: [int(x) for x in d.name.split(".")])
    for part in ("host/fxr", "shared/Microsoft.NETCore.App"):
        d = newest(dn / part); shutil.copytree(d, out / "dotnet" / part / d.name)
    shutil.copytree(REPO / "runtime/src", out / "src/runtime/src")
    for n in ("recomp.yml", "MAP.txt"): copy(REPO / "projects/ffcc" / n, out / "src/projects/ffcc" / n)

    # ---- Python: runs the installation, and makes the texture packs
    import numpy
    base, skip = pathlib.Path(sys.base_prefix), shutil.ignore_patterns("__pycache__", "test", "tests", "idlelib", "tkinter", "turtledemo", "ensurepip", "venv", "lib2to3", "site-packages",
        "*.lib", "*.pyi", "*.a", "*.h", "f2py", "_pyinstaller", "_examples", "pydoc_data", "*.pdb")
    for f in [base / "python.exe", *base.glob("python3*.dll"), *base.glob("vcruntime*.dll"), *base.glob("LICENSE*")]: copy(f, out / "python" / f.name)
    shutil.copytree(base / "Lib", out / "python/Lib", ignore=skip)
    shutil.copytree(base / "DLLs", out / "python/DLLs", ignore=shutil.ignore_patterns("_test*", "tcl*", "tk*", "_tkinter*", "*.pdb", "*.lib", "*.ico", "*.cat"))
    np = pathlib.Path(numpy.__file__).parent
    shutil.copytree(np, out / "python/Lib/site-packages/numpy", ignore=skip)
    if (np.parent / "numpy.libs").exists(): shutil.copytree(np.parent / "numpy.libs", out / "python/Lib/site-packages/numpy.libs")
    import remaster_textures
    if remaster_textures.stale(): sys.exit("The places of these areas' textures are out of date, run remaster_textures.py --learn: " + ", ".join(remaster_textures.stale()))
    for f in ("extract_disc.py", "remaster_textures.py"): copy(REPO / "scripts/ffcc" / f, out / "tools" / f)
    shutil.copytree(REPO / "scripts/ffcc/remaster", out / "tools/remaster", ignore=skip)
    copy(REPO / "installer/install.py", out / "tools/install.py")

    # ---- papers of what is passed on
    lic = out / "licenses"
    copy(tc / "LICENSE.TXT", lic / "llvm-mingw.txt")
    for d in sorted((tc / "share").rglob("COPYING*")): copy(d, lic / ("mingw-w64-" + "-".join(d.relative_to(tc / "share").parts)))
    for f in importlib.metadata.files("numpy") or []:
        if "licen" in str(f).lower() and f.locate().is_file(): copy(f.locate(), lic / ("numpy-" + "-".join(f.parts[1:])))
    cache = (build / "CMakeCache.txt").read_text(encoding="utf8")
    places = [pathlib.Path(p) for p in re.findall(r"^\w+_SOURCE_DIR:STATIC=(.+)$", cache, re.M)] + [pathlib.Path(p) for p in re.findall(r"^FETCHCONTENT_SOURCE_DIR_\w+:PATH=(.+)$", cache, re.M)]
    for p in places:
        if not p.is_dir() or p == REPO / "runtime": continue
        for f in p.iterdir():
            if f.is_file() and re.match(r"(licen[sc]e|copying|copyright|ftl)", f.name, re.I): copy(f, lic / (p.name + "-" + f.name + ("" if f.suffix else ".txt")))

    regions = {}
    for r in a.region:
        name, places = r.split("=", 1)
        regions[name] = region(name, *(pathlib.Path(p).resolve() for p in places.split(",")), build, edge, out, a.jobs)

    version = subprocess.run(["git", "-C", str(REPO), "describe", "--always", "--dirty", "--tags"], text=True, capture_output=True).stdout.strip()
    json.dump({"version": version, "translated": translated, "product": product, "link": link,
               "link_flags": ["-O3", "-DNDEBUG", "-mwindows"], "includes": sorted(roots.values()), "regions": regions}, open(out / "kit.json", "w"), indent=1)
    size = lambda p: sum(f.stat().st_size for f in p.rglob("*") if f.is_file()) / 1e6
    print("kit %s: %.0f MB (%s)" % (version, size(out), ", ".join("%s %.0f" % (d.name, size(d)) for d in sorted(out.iterdir()) if d.is_dir())))

if __name__ == "__main__":
    main()
