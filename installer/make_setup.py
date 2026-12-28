#!/usr/bin/env python3
"""Makes the one file players download out of a kit:

    python installer/make_setup.py <kit> <Setup.exe> [--servers <servers.txt>]

--servers replaces the list of online servers that comes with the game, to pass the setup on with a server of one's own.
Setup.cs is compiled with the C# compiler that is part of Windows; the kit is attached to it as a zip.
"""
import argparse, os, pathlib, struct, subprocess, sys, tempfile, zipfile

HERE = pathlib.Path(__file__).resolve().parent
CSC = pathlib.Path(os.environ.get("SystemRoot", "C:/Windows")) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("kit", type=pathlib.Path); ap.add_argument("out", type=pathlib.Path); ap.add_argument("--servers", type=pathlib.Path)
    a = ap.parse_args()
    if not (a.kit / "kit.json").is_file(): sys.exit("this is not a finished kit: %s" % a.kit)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    refs = ["System.dll", "System.Core.dll", "System.Drawing.dll", "System.Windows.Forms.dll", "System.IO.Compression.dll", "System.IO.Compression.FileSystem.dll"]
    subprocess.check_call([str(CSC), "/nologo", "/target:winexe", "/platform:x64", "/optimize+", "/utf8output", "/out:%s" % a.out.resolve(),
                           "/win32manifest:%s" % (HERE / "setup.manifest"), *["/r:" + r for r in refs], str(HERE / "Setup.cs")])
    with tempfile.TemporaryFile(dir=a.out.parent) as t:
        with zipfile.ZipFile(t, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for f in sorted(a.kit.rglob("*")):
                name = f.relative_to(a.kit).as_posix()
                if f.is_dir(): z.writestr(name + "/", b"") if not any(f.iterdir()) else None
                elif name == "app/servers.txt" and a.servers: z.write(a.servers, name)
                else: z.write(f, name)
        size = t.tell(); t.seek(0)
        with open(a.out, "ab") as o:
            while block := t.read(1 << 20): o.write(block)
            o.write(struct.pack("<q", size) + b"FFCCKIT1")
    print("%s: %.0f MB" % (a.out, a.out.stat().st_size / 1e6))

if __name__ == "__main__":
    main()
