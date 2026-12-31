"""Writes <region>/addresses.txt and MAP.txt from the symbol lists of FFCC-Decomp: python make_table.py <FFCC-Decomp/config>

One line for each function or object that both versions have: PAL address, address there, size in PAL, size there, kind, name.
"""
import collections, pathlib, re, sys

def symbols(path):
    out = []
    for line in open(path, encoding="utf8"):
        m = re.match(r"(\S+) = \S+:0x([0-9A-F]+); // type:(function|object)(?: size:0x([0-9A-F]+))?", line)
        if m: out.append((m[1], int(m[2], 16), m[3], int(m[4] or "0", 16)))
    return out

def main(region, code):
    config, here = pathlib.Path(sys.argv[1]), pathlib.Path(__file__).resolve().parent / region
    here.mkdir(exist_ok=True)
    pal, usa = (symbols(config / v / "symbols.txt") for v in ("GCCP01", code))
    once = [collections.Counter(s[0] for s in side) for side in (pal, usa)]
    there = {s[0]: s for s in usa}
    rows = [(a, there[n][1], size, there[n][3], kind[0], n) for n, a, kind, size in pal
            if once[0][n] == once[1][n] == 1 and there[n][2] == kind and not re.match(r"(lbl|fn|gap)_", n)]
    (here / "addresses.txt").write_text("".join("%08x %08x %x %x %s %s\n" % r for r in sorted(rows)), encoding="utf8", newline="\n")
    (here / "MAP.txt").write_text("".join("%08x %s\n" % (a, n) for a, n in sorted((s[1], s[0]) for s in usa if s[2] == "function")), encoding="utf8", newline="\n")
    print(region + ":", len(rows), "in both")

main("usa", "GCCE01")
main("japan", "GCCJGC")
