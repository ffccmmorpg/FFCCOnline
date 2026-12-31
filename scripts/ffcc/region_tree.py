#!/usr/bin/env python3
"""Makes the source tree for the American (GCCE01) or Japanese disc (GCCJGC) out of this one, which is written for the European (GCCP01).

    python scripts/ffcc/region_tree.py <usa or japan> <out dir> [--dol <main.dol of that disc>]

The programs are the same source compiled again, so nearly all that we name by its address is there in each of them, and
projects/ffcc/regions/<region>/addresses.txt says where. What is not a matter of addresses is under #if FFCC_USA or FFCC_JAPAN
in the sources. Files that did not change keep their time, so that only what is new gets compiled.
"""
import argparse, bisect, hashlib, pathlib, re, sys

REPO = pathlib.Path(__file__).resolve().parents[2]
WORD = re.compile(r"(0x|\(|func_)(80[0-3][0-9a-fA-F]{5})(?![0-9a-fA-F])")

# Of each: the disc's name, its letter, what we call it, r13 and r2, and the sum of its program.
REGIONS = {"usa": ("GCCE01", "E", "USA", 0x803353A0, 0x803365E0, "c1bbe2df153a271c3bbc233dfdbb1f8054f9d60f9aa288d12410cad80fbad470"),
           "japan": ("GCCJGC", "J", "Japan", 0x803531C0, 0x803543C0, "e1f93e6af78c05d8e425df4ce000c4278de0969bf245804567e9541062c2b537")}

class Table:
    def __init__(self, region):
        self.rows = []
        for line in open(REPO / "projects/ffcc/regions" / region / "addresses.txt", encoding="utf8"):
            pal, usa, size, there, kind, name = line.rstrip("\n").split(" ", 5)
            self.rows.append((int(pal, 16), int(usa, 16), int(size, 16), int(there, 16), kind, name))
        self.at = [r[0] for r in self.rows]
        self.fixed = {}                                     # r13 and r2 point between things
        self.starts = {r[1] for r in self.rows if r[4] == "f"}
    def find(self, a):
        """The row an address belongs to; the innermost if one lies within another."""
        for i in range(bisect.bisect_right(self.at, a) - 1, -1, -1):
            r = self.rows[i]
            if r[0] <= a < r[0] + max(r[2], 1): return r
            if a - r[0] > 0x40000: return None
    def moved(self, a):
        if a in self.fixed: return self.fixed[a]
        r = self.find(a)
        if r: return r[1] + a - r[0]
        i = bisect.bisect_right(self.at, a)                 # without a name of its own: only if both neighbours moved alike
        if 0 < i < len(self.rows):
            before, after = (self.rows[k][1] - self.rows[k][0] for k in (i - 1, i))
            if before == after: return a + before

def ours(text):
    """For each line: +1 only in our build, -1 never in our build, 0 in both."""
    stack = []
    for line in text.split("\n"):
        s = line.strip()
        if s.startswith("#if"):
            named = "RECOMP_PROJECT_FFCC" in s
            stack.append(0 if not named else -1 if "!def" in s or s.startswith("#ifndef") else 1)
        elif s.startswith("#else") and stack: stack[-1] = -stack[-1]
        elif s.startswith("#endif") and stack: stack.pop()
        yield line, -1 if -1 in stack else 1 if 1 in stack else 0

def versions(text, region):
    """For each line: whether it is under an #if about the version of the game. Such lines already have the right addresses, or are not for
    this version; those of an #else that is for this one are written for the European like all others."""
    mine, stack = "FFCC_" + region.upper(), []
    for line in text.split("\n"):
        s = line.strip()
        if s.startswith("#if"):
            about = re.search(r"FFCC_(USA|JAPAN)", s) is not None
            true = about and ((mine in s) != ("!" in s))
            stack.append([about, true, about and (not true or "!" not in s)])
        elif s.startswith("#elif") and stack and stack[-1][0]:
            true = not stack[-1][1] and mine in s
            stack[-1] = [True, stack[-1][1] or true, True]
        elif s.startswith("#else") and stack and stack[-1][0]: stack[-1][2] = stack[-1][1]
        elif s.startswith("#endif") and stack: stack.pop()
        yield any(x[2] for x in stack)

def convert(table, name, text, whole, lost, inside, region):
    stubs = name.endswith("ffcc_link_stubs.cpp")            # its functions have Mario Kart's names; only what they forward to is ours
    def move(m):
        if stubs and m[1] != "0x": return m[0]
        a = int(m[2], 16)
        if a < 0x80003100: return m[0]                      # the console's own low memory
        b = table.moved(a)
        if b is None and note is not None and m.start() > note: return m[0]
        if b is None: lost.append("%s: %s" % (name, m[2])); return m[0]
        r = table.find(a)
        if note is not None and m.start() > note: return m[1] + "%08X" % b
        if r and r[4] == "f" and r[0] != a and r[2] != r[3]: lost.append("%s: %s, within %s, which has another size" % (name, m[2], r[5]))
        elif r and r[4] == "f" and r[0] != a: inside.append("%s: %s in %s" % (name, m[2], r[5]))
        elif r and r[4] == "o" and r[2] != r[3]: inside.append("%s: %s in %s, which has another size" % (name, m[2], r[5]))
        return m[1] + ("%08X" if m[1] == "func_" or m[2] != m[2].lower() else "%08x") % b
    out = []
    for (line, side), done in zip(ours(text), versions(text, region)):
        note = line.index("//") if "//" in line else None   # an address in a comment
        if done: pass
        elif whole or side == 1: line = WORD.sub(move, line)
        else:                                               # a Mario Kart hook that would land on one of the game's functions
            m = re.search(r"PPC_NATIVE_OVERRIDE\w*\((80[0-3][0-9a-fA-F]{5})", line)
            if m and int(m[1], 16) in table.starts: line = ""
        out.append(line)
    return "\n".join(out)

def put(path, data):
    if path.is_file() and path.read_bytes() == data: return
    path.parent.mkdir(parents=True, exist_ok=True); path.write_bytes(data)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("region", choices=REGIONS); ap.add_argument("out", type=pathlib.Path); ap.add_argument("--dol", type=pathlib.Path)
    a = ap.parse_args()
    table, lost, inside, kept = Table(a.region), [], [], set()
    y = (REPO / "projects/ffcc/recomp.yml").read_text(encoding="utf8")
    code, letter, title, r13, r2, dol = REGIONS[a.region]
    if a.dol and hashlib.sha256(a.dol.read_bytes()).hexdigest() != dol: sys.exit("this is not the program of %s: %s" % (code, a.dol))
    table.fixed = {int(re.search(k + r": (\w+)", y)[1], 16): v for k, v in (("sda_base", r13), ("sda2_base", r2))}
    for top in ("runtime", "aurora-main", "projects/ffcc"):
        for f in sorted((REPO / top).rglob("*")):
            rel = f.relative_to(REPO)
            if not f.is_file() or "regions" in rel.parts or rel.name in ("main.dol", "recomp.yml", "MAP.txt", "MAP.full.txt"): continue
            data, kept = f.read_bytes(), kept | {rel}
            if top == "runtime" and f.suffix in (".cpp", ".h", ".inl"):
                data = convert(table, rel.as_posix(), data.decode("utf8", "surrogateescape"), "hle/ffcc/" in rel.as_posix(), lost, inside, a.region).encode("utf8", "surrogateescape")
            put(a.out / rel, data)
    if lost: sys.exit("no address in this version for:\n  " + "\n  ".join(sorted(set(lost))))
    for f in (a.out / "runtime").rglob("*"):
        if f.is_file() and f.relative_to(a.out) not in kept: f.unlink()
    put(a.out / "projects/ffcc/MAP.txt", (REPO / "projects/ffcc/regions" / a.region / "MAP.txt").read_bytes())
    if a.dol: put(a.out / "projects/ffcc/main.dol", a.dol.read_bytes())
    for old, new in (("ffcc-gccp01", "ffcc-" + code.lower()), ("Chronicles PAL", "Chronicles " + title), ("GCCP01", code), ("region: P", "region: " + letter),
                     (r"sda_base: \w+", "sda_base: 0x%08X" % r13), (r"sda2_base: \w+", "sda2_base: 0x%08X" % r2),
                     (r"sha256: \w+", "sha256: " + dol),
                     (r"native_registration_exclude: \[.*\]", "native_registration_exclude: []")): y = re.sub(old, new, y)
    def entry(m):                                           # debugger functions may be missing: then there is nothing to leave out
        b = table.moved(int(m[2], 16))
        return m[1] + "%08X" % b + m[3] if b else ""
    y = re.sub(r'(?m)^( *- "0x)(\w{8})(".*\n)', entry, y)
    put(a.out / "projects/ffcc/recomp.yml", y.encode("utf8"))
    for x in sorted(set(inside)): print("look at", x)
    print("ready:", a.out)

if __name__ == "__main__": main()
