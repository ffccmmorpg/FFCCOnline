#!/usr/bin/env python3
"""Makes the download for RecompLauncher out of a finished setup:

    python installer/make_zip.py <Setup.exe> <out folder>

It is the same program under the game's name, with recomplauncher.json beside it. See "RecompLauncher" in docs/ffcc.md.
"""
import pathlib, sys, zipfile
from make_setup import version

ROOT = pathlib.Path(__file__).resolve().parents[1]

def main(setup, folder):
    out = pathlib.Path(folder) / ("FFCCOnline-%s-Windows-x64.zip" % version())
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:                    # the kit in the program is packed already
        z.write(setup, "FFCCOnline.exe")
        for name in ("recomplauncher.json", "LICENSE", "THIRD-PARTY-NOTICES.md"): z.write(ROOT / name, name)
    print("%s: %.0f MB" % (out, out.stat().st_size / 1e6))

if __name__ == "__main__":
    if len(sys.argv) != 3: sys.exit(__doc__)
    main(*sys.argv[1:])
