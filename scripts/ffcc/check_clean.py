#!/usr/bin/env python3
"""Looks for anything from the game in what is about to be published.

    python scripts/ffcc/check_clean.py <disc folder> [--obb <remaster .obb>] [--history] [--dir <folder> ...]

Checks the files git would publish here (and with --history every version of every file it ever had), or whole folders such
as the installer's kit. The disc is cut into pieces of 32 bytes, and those pieces are looked for at every place of every
file, packed streams included. Repeating, very plain pieces do not count: they are in every program. Prints what it finds.
Whether a name, a number or a sentence that people wrote down themselves may be published is not something it can tell.
"""
import argparse, collections, io, os, pathlib, re, subprocess, sys, zipfile, zlib
import numpy as np

PIECE = 32
KINDS = re.compile(r"\.(iso|gcm|rvz|gcz|ciso|dol|rel|elf|obb|tpl|thp|adp|dsp|str|fnt|mid|chm|cha|chd|cfd|cfl|mpl|otm|mid|pdt|ptx|fpx|se|wd|bgm|dds|astc|sav|gci|raw)$", re.I)
MUL = np.uint64(0x9E3779B97F4A7C15)

def words(data, start):
    n = (len(data) - start) // 8
    return np.frombuffer(data, "<u8", n, start) if n > 0 else np.zeros(0, "<u8")

def mix(w):                                                  # one number for four words in a row
    with np.errstate(over="ignore"):
        h = np.zeros(max(len(w) - 3, 0), np.uint64)
        for k in range(4): h = (h ^ w[k:len(w) - 3 + k]) * MUL; h ^= h >> np.uint64(29)
    return h

def rich(data, at):                                          # enough different bytes to mean something
    piece = data[at:at + PIECE]
    if len(set(piece)) < 14: return False
    for size in "<u1", "<u2", ">u2", "<u4", ">u4":           # a table that only counts
        if len(np.unique(np.diff(np.frombuffer(piece, size).astype(np.int64)))) <= 2: return False
    return True

class Pieces:
    def __init__(self): self.parts = []; self.names = []
    def add(self, name, data):
        w = words(data, 0)
        h = mix(w)[::4]
        if len(h): self.parts.append((h, len(self.names))); self.names.append(name)
    def close(self):
        self.all = np.concatenate([h for h, _ in self.parts]); owner = np.concatenate([np.full(len(h), i, np.int32) for h, i in self.parts])
        order = np.argsort(self.all, kind="stable"); self.all, self.owner = self.all[order], owner[order]; self.parts = []
        self.quick = np.zeros(1 << 26, bool); self.quick[self.all >> np.uint64(38)] = True
    def find(self, data):
        hits = collections.Counter()
        first = None
        for start in range(8):
            h = mix(words(data, start))
            if not len(h): continue
            maybe = np.nonzero(self.quick[h >> np.uint64(38)])[0]
            j = np.minimum(np.searchsorted(self.all, h[maybe]), len(self.all) - 1)
            true = self.all[j] == h[maybe]
            for i, k in zip(maybe[true], j[true]):
                at = start + int(i) * 8
                if rich(data, at):
                    hits[self.names[self.owner[k]]] += 1
                    if first is None: first = at
        return hits, first

def inside(name, data, depth=0):
    """The data, and what is packed in it."""
    yield name, data
    if depth > 2: return
    if data[:4] == b"PK\3\4":
        try:
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                for i in z.infolist():
                    if i.file_size and i.file_size < 1 << 29: yield from inside(name + "!" + i.filename, z.read(i), depth + 1)
        except zipfile.BadZipFile: pass
    elif data[:2] == b"\x1f\x8b":
        try: yield from inside(name + "!gz", zlib.decompress(data, 31), depth + 1)
        except zlib.error: pass

def published(history):
    git = lambda *a, **k: subprocess.run(["git", *a], check=True, capture_output=True, **k).stdout
    if not history:
        for n in git("ls-files", "-z", "--cached", "--others", "--exclude-standard").decode("utf8").split("\0"):
            if n and os.path.isfile(n): yield n, pathlib.Path(n).read_bytes()
        return
    names = {}
    for line in git("rev-list", "--objects", "HEAD").decode("utf8", "replace").splitlines():
        oid, _, name = line.partition(" ")
        if name: names.setdefault(oid, name)
    p = subprocess.Popen(["git", "cat-file", "--batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    for oid, name in names.items():
        p.stdin.write(oid.encode() + b"\n"); p.stdin.flush()
        _, kind, size = p.stdout.readline().split()
        data = p.stdout.read(int(size)); p.stdout.read(1)
        if kind == b"blob": yield "%s (%s)" % (name, oid[:8]), data
    p.stdin.close()

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("disc", type=pathlib.Path); ap.add_argument("--obb", type=pathlib.Path)
    ap.add_argument("--history", action="store_true"); ap.add_argument("--dir", type=pathlib.Path, action="append", default=[])
    a = ap.parse_args()
    pieces, count = Pieces(), 0
    for f in sorted(a.disc.rglob("*")):
        if f.is_file(): pieces.add("disc:" + f.relative_to(a.disc).as_posix(), f.read_bytes()); count += 1
    if a.obb:
        with zipfile.ZipFile(a.obb) as z:
            for i in z.infolist():
                if i.file_size and i.file_size < 1 << 29: pieces.add("remaster:" + i.filename, z.read(i)); count += 1
    pieces.close()
    print("%d files of the game, %.0f million pieces" % (count, len(pieces.all) / 1e6), flush=True)
    todo = ((str(f), f.read_bytes()) for d in a.dir for f in sorted(d.rglob("*")) if f.is_file()) if a.dir else published(a.history)
    looked = size = bad = 0
    for name, data in todo:
        looked += 1; size += len(data)
        if KINDS.search(name.split(" (")[0]): print("KIND   %s (%d bytes)" % (name, len(data))); bad += 1
        for inner, part in inside(name, data):
            hits, at = pieces.find(part)
            if hits:
                bad += 1
                print("PIECES %s: %d, the first at %d, from %s" % (inner, sum(hits.values()), at, ", ".join("%s x%d" % h for h in hits.most_common(3))))
                print("       %r" % part[at:at + PIECE])
    print("%d files, %.0f MB looked through, %d to look at" % (looked, size / 1e6, bad))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
