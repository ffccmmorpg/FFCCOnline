#!/usr/bin/env python3
"""Put a playable, copyable folder together from a finished build:

    python scripts/ffcc/package.py build-ffcc <out folder>

The result holds no disc files, settings, characters or saves. On its first start the game asks for the
player's own disc image and unpacks it into <out folder>/game; after that the whole folder can be moved
to another PC. WiiCompiled.exe itself is translated from the game's program, see docs/ffcc.md.
"""
import argparse, pathlib, shutil, sys

KEEP = ["WiiCompiled.exe", "dsp_coef.bin", "initial_pipeline_cache.db", "servers.txt"]

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build", type=pathlib.Path); ap.add_argument("out", type=pathlib.Path)
    a = ap.parse_args()
    missing = [n for n in KEEP if not (a.build / n).is_file()]
    if missing: print("not a finished build, missing:", ", ".join(missing)); return 2
    if a.out.exists() and any(a.out.iterdir()): print("the output folder is not empty:", a.out); return 2
    a.out.mkdir(parents=True, exist_ok=True)
    for f in [a.build / n for n in KEEP] + sorted(a.build.glob("*.dll")): shutil.copy2(f, a.out / f.name)
    shutil.copytree(a.build / "wii_bootstrap", a.out / "wii_bootstrap")
    (a.out / "portable.txt").write_text("Everything the game saves is kept in the UserData folder here.\n")
    print("%.0f MB in %s" % (sum(f.stat().st_size for f in a.out.rglob("*") if f.is_file()) / 1e6, a.out))
    return 0

if __name__ == "__main__":
    sys.exit(main())
