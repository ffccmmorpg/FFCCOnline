#!/usr/bin/env python3
"""Put a playable, copyable folder together from a finished build:

    python scripts/ffcc/package.py build-ffcc <out folder>

The result holds no disc files, settings, characters or saves. On its first start the game asks for the
player's own disc image and unpacks it into <out folder>/game; after that the whole folder can be moved
to another PC. WiiCompiled.exe itself is translated from the game's program, see docs/ffcc.md.
"""
import argparse, os, pathlib, re, shutil, struct, sys

KEEP = ["WiiCompiled.exe", "dsp_coef.bin", "initial_pipeline_cache.db", "servers.txt"]
PAPERS = ["LICENSE", "THIRD-PARTY-NOTICES.md"]
REPO = pathlib.Path(__file__).resolve().parents[2]
SYSTEM = pathlib.Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32"
# Microsoft's C++ runtime, which not every PC has. Microsoft allows it to be passed on beside a program.
RUNTIME = re.compile(r"(msvcp|vcruntime|concrt|vccorlib)\d+\w*\.dll", re.I)

def imports(path):
    """The libraries a program or library needs from the start (and those it loads on first use)."""
    data = path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, extra = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table = [struct.unpack_from("<IIII", data, pe + 24 + extra + i * 40 + 8) for i in range(sections)]
    def at(rva):
        return next(raw + rva - start for size, start, length, raw in table if start <= rva < start + max(size, length))
    names = set()
    for index, step, field in ((1, 20, 12), (13, 32, 4)):
        rva = struct.unpack_from("<I", data, pe + 24 + 112 + index * 8)[0]
        entry = at(rva) if rva else 0
        while entry and (name := struct.unpack_from("<I", data, entry + field)[0]):
            start = at(name)
            names.add(data[start:data.index(b"\0", start)].decode())
            entry += step
    return names

def complete(out):
    """Add the Microsoft runtime files and name whatever would still be missing on another PC."""
    missing, todo = set(), [f for f in out.iterdir() if f.suffix.lower() in (".exe", ".dll")]
    while todo:
        for name in imports(todo.pop()):
            if (out / name).exists() or name.lower().startswith(("api-ms-win", "ext-ms-win")): continue
            if not (SYSTEM / name).exists(): missing.add(name)
            elif RUNTIME.fullmatch(name): todo.append(pathlib.Path(shutil.copy2(SYSTEM / name, out / name)))
    return missing

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build", type=pathlib.Path); ap.add_argument("out", type=pathlib.Path)
    a = ap.parse_args()
    missing = [n for n in KEEP if not (a.build / n).is_file()]
    if missing: print("not a finished build, missing:", ", ".join(missing)); return 2
    if a.out.exists() and any(a.out.iterdir()): print("the output folder is not empty:", a.out); return 2
    a.out.mkdir(parents=True, exist_ok=True)
    for f in [a.build / n for n in KEEP] + sorted(a.build.glob("*.dll")): shutil.copy2(f, a.out / f.name)
    for n in PAPERS: shutil.copy2(REPO / n, a.out / n)
    shutil.copytree(a.build / "wii_bootstrap", a.out / "wii_bootstrap")
    if lost := complete(a.out): print("this would not start on another PC, missing:", ", ".join(sorted(lost))); return 2
    (a.out / "portable.txt").write_text("Everything the game saves is kept in the UserData folder here.\n")
    print("%.0f MB in %s" % (sum(f.stat().st_size for f in a.out.rglob("*") if f.is_file()) / 1e6, a.out))
    return 0

if __name__ == "__main__":
    sys.exit(main())
