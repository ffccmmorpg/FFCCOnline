"""The letters of the game's four fonts, drawn anew from the remaster's two: DF FuUn, the very typeface of gc44 and subfont, and
PopHappiness, the nearest to gc22 and gc23. Every letter keeps its place and size on the sheet, and the outline, glow or shadow is
drawn around it as the disc has it. What the remaster's fonts lack, such as letters with accents, stays the disc's."""
import inspect, os, re, struct, zipfile
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
import numpy as np
from . import crop, disc, menus, unity

FINE = 2                                        # drawn so many times larger first, for smooth edges
# How sharp, the remaster's typeface, and what is around the letter; sizes in pixels of the disc.
FONTS = {"gc22": (4, "pop", ("outline", 1.95)), "gc23": (4, "pop", ("outline", 1.9)),
         "gc44": (3, "fuun", ("glow", (1, .91, .87, .82, .77, .68, .58, .48, .39, .29, .21, .14, .09, .03, .03, .01, .01, 0))),
         "subfont": (4, "fuun", ("carved", None))}
_FUUN, _POP = "assets/bin/Data/b3abde02bd2b58f42a9c78f86d9783c2", "assets/bin/Data/sharedassets2.assets.split"
_POP_NAME = b"FOT-POPHAPPINESSSTD-EB SDF"


def rules():
    """What the table depends on."""
    return "".join(map(inspect.getsource, (learn, _ink, _near, _spot, Outlines, Sheet))) + repr(FONTS)


def bundles(archive):
    parts = [n for n in archive.namelist() if n.startswith(_POP)]
    return sorted(parts, key=lambda n: int(n[len(_POP):])) + [n for n in archive.namelist() if n == _FUUN]


def originals(folder):
    """{file name of the first pass: texture}, with "cells": {letter: its corner on the sheet} and "cell", its size."""
    out = {}
    for where in disc.menus(folder):            # each language has its own copy; only subfont differs, between English and the others
        for t in disc.loose(folder, where, (".fnt",)):
            t["name"] = t["name"].lower()
            if t["name"] not in FONTS or t.get("indexed") != 8:
                continue
            t["picture"], t["files"] = disc.menu_picture(t)
            if t["files"][0] in out:
                continue
            with open(os.path.join(folder, "files", "dvd", where, t["file"]), "rb") as f:
                b = f.read()
            for kind, p, _ in disc._chunks(b, 16, len(b)):
                if kind == b"INFO":
                    w, h, across = struct.unpack_from(">III", b, p)
                elif kind == b"DATA":
                    t["cell"], t["cells"] = (w, h), {}
                    for low in range(256):
                        n = struct.unpack_from(">H", b, p)[0]
                        for at in range(p + 2, p + 2 + n * 8, 8):
                            i, high = struct.unpack_from(">HB", b, at)
                            letter = _wide(high, low) if high else low
                            if letter:
                                t["cells"][letter] = i % across * w, i // across * h
                        p += 2 + n * 8
            out[t["files"][0]] = t
    return out


def _wide(high, low):
    """The Japanese version's letters: Shift-JIS, of which its own few signs are no letters."""
    try:
        return ord(bytes((high, low)).decode("cp932"))
    except (UnicodeDecodeError, TypeError):
        return None


class Outlines:
    """A TrueType font: letters as curves."""

    def __init__(self, b):
        self.b, self.known = b, {}
        self.at = {b[p:p + 4]: struct.unpack_from(">I", b, p + 8)[0] for p in range(12, 12 + 16 * struct.unpack_from(">H", b, 4)[0], 16)}
        p = self.at[b"cmap"]
        for i in range(struct.unpack_from(">H", b, p + 2)[0]):
            platform, encoding, q = struct.unpack_from(">HHI", b, p + 4 + 8 * i)
            if (platform, encoding) == (3, 1):
                self.map = p + q
        self.long = struct.unpack_from(">h", b, self.at[b"head"] + 50)[0]

    def _glyph(self, letter):
        n = struct.unpack_from(">H", self.b, self.map + 6)[0]           # twice the number of segments
        for i in range(0, n, 2):
            end, first, shift, near = (struct.unpack_from(">H", self.b, self.map + 14 + i + k)[0] for k in (0, n + 2, 2 * n + 2, 3 * n + 2))
            if letter <= end:
                if letter < first:
                    return 0
                if near:
                    g = struct.unpack_from(">H", self.b, self.map + 16 + 3 * n + i + near + 2 * (letter - first))[0]
                    return (g + shift) % 65536 if g else 0
                return (letter + shift) % 65536
        return 0

    def lines(self, letter):
        """[closed line of points] with y downwards, or None."""
        g = self._glyph(letter)
        if not g:
            return None
        a, z = struct.unpack_from(">II", self.b, self.at[b"loca"] + 4 * g) if self.long else (
            2 * k for k in struct.unpack_from(">HH", self.b, self.at[b"loca"] + 2 * g))
        p = self.at[b"glyf"] + a
        count = struct.unpack_from(">h", self.b, p)[0] if z > a else 0
        if count <= 0:                          # empty, or put together from others, which no letter here is
            return None
        ends = struct.unpack_from(">%dH" % count, self.b, p + 10)
        p += 10 + 2 * count
        p += 2 + struct.unpack_from(">H", self.b, p)[0]
        flags = []
        while len(flags) <= ends[-1]:
            f = self.b[p]
            p += 1
            flags += [f] * (1 + (self.b[p] if f & 8 else 0))
            p += f >> 3 & 1
        axes = []
        for short, same in ((2, 16), (4, 32)):
            v, out = 0, []
            for f in flags:
                if f & short:
                    v += self.b[p] if f & same else -self.b[p]
                    p += 1
                elif not f & same:
                    v += struct.unpack_from(">h", self.b, p)[0]
                    p += 2
                out.append(v)
            axes.append(out)
        points, out, first = np.array([axes[0], [-y for y in axes[1]]], float).T, [], 0
        for end in ends:
            ring, on = points[first:end + 1], [f & 1 for f in flags[first:end + 1]]
            first = end + 1
            full = []                           # with the points between two controls written out
            for i in range(len(ring)):
                full.append((ring[i], on[i]))
                if not on[i] and not on[(i + 1) % len(ring)]:
                    full.append(((ring[i] + ring[(i + 1) % len(ring)]) / 2, 1))
            start = next(i for i, x in enumerate(full) if x[1])
            full = full[start:] + full[:start + 1]
            line = [full[0][0]]
            for i in range(1, len(full)):
                if full[i][1] and full[i - 1][1]:
                    line.append(full[i][0])
                elif full[i][1]:
                    a, c, z = line[-1], full[i - 1][0], full[i][0]
                    line += [a * (1 - s) ** 2 + 2 * c * s * (1 - s) + z * s * s for s in np.arange(1, 13) / 12]
            out.append(np.array(line))
        return out

    def draw(self, letter, width, height):
        """How much of every pixel the letter covers when it just fills width * height."""
        if letter not in self.known:
            self.known[letter] = self.lines(letter)
        lines = self.known[letter]
        if lines is None:
            return None
        low, high = np.min([x.min(0) for x in lines], 0), np.max([x.max(0) for x in lines], 0)
        steps = 4                               # lines looked at in every row
        lines = [(x - low) / (high - low) * (width, height * steps) for x in lines]
        x0, y0, x1, y1 = np.concatenate([np.concatenate([x[:-1], x[1:]], 1) for x in lines]).T
        down = y1 > y0
        first, last = (np.ceil(f(y0, y1) - .5).astype(int) for f in (np.minimum, np.maximum))
        count = last - first
        edge = np.repeat(np.arange(len(x0)), count)
        row = np.arange(len(edge)) - np.repeat(np.cumsum(count) - count, count) + first[edge]
        x = x0[edge] + (row + .5 - y0[edge]) * (x1 - x0)[edge] / (y1 - y0)[edge]
        order = np.lexsort((x, row))
        row, x = row[order], x[order].clip(0, width)
        inside = np.cumsum(np.where(down[edge], 1, -1)[order]) != 0     # it ends at 0 in every row
        begins = inside & ~np.concatenate([[False], inside[:-1]])
        ends = ~inside
        whole, part = np.zeros((2, height, width + 2))
        for which, sign in ((ends, 1), (begins, -1)):
            at = x[which].astype(int)
            np.add.at(whole, (row[which] // steps, at), sign)
            np.add.at(part, (row[which] // steps, at), sign * (x[which] - at))
        whole = whole[:, ::-1].cumsum(1)[:, ::-1]
        return ((whole[:, 1:width + 1] + part[:, :width]) / steps).clip(0, 1)


class Sheet:
    """A sheet that holds, for every letter, the distance from its edge."""

    def __init__(self, d):
        self.known = {}
        for kind, x, _ in unity._objects(d):
            if kind == unity.TEXTURE_2D and _POP_NAME in x[:64]:
                p = (4 + struct.unpack_from("<I", x)[0] + 3) & ~3
                w, h = struct.unpack_from("<2i", x, p + 8)
                self.sheet = np.frombuffer(x, np.uint8, w * h, p + 80).reshape(h, w)[::-1]
            elif kind == 114 and _POP_NAME in x[:64]:
                self.places = self._table(x)

    @staticmethod
    def _table(x):
        """{letter: x, y from below, width, height}"""
        glyphs = {}
        for p in range(100, 1500, 4):
            n = struct.unpack_from("<i", x, p)[0]
            if 50 < n < 6000 and p + 8 + 48 * n < len(x):
                rows = [struct.unpack_from("<I5f4if", x, p + 4 + 48 * i) for i in range(n)]
                if all(r[10] == 1 for r in rows):
                    glyphs = {r[0]: r[6:10] for r in rows}
                    break
        else:
            raise unity.BadBundle("a font without a table")
        p += 4 + 48 * n
        n = struct.unpack_from("<i", x, p)[0]
        return {letter: glyphs[g] for _, letter, g, _ in struct.iter_unpack("<iIIf", x[p + 4:p + 4 + 16 * n]) if g in glyphs}

    def _bounds(self, letter):
        """The letter with some room, and its left, top, right and lower end there."""
        x, y, w, h = self.places[letter]
        y = len(self.sheet) - y - h
        cut = self.sheet[y - 3:y + h + 3, x - 3:x + w + 3, None]
        big = crop.resample(cut, 0, 0, w + 6, h + 6, (w + 6) * 12, (h + 6) * 12)[..., 0] > 128
        rows, columns = np.nonzero(big.any(1))[0], np.nonzero(big.any(0))[0]
        return cut[..., 0].astype(float), columns[0] / 12, rows[0] / 12, (columns[-1] + 1) / 12, (rows[-1] + 1) / 12

    def draw(self, letter, width, height):
        if letter not in self.places or not self.places[letter][2]:
            return None
        if letter not in self.known:
            self.known[letter] = self._bounds(letter)
        cut, left, top, right, low = self.known[letter]
        across, down = (np.arange(width) + .5) / width, (np.arange(height) + .5) / height
        x = left + across * (right - left) - .5
        y = top + down * (low - top) - .5
        out = _sample(_sample(cut, y).T, x).T
        return ((out - 128) * .2 + .5).clip(0, 1)


def _sample(a, at):
    """Rows of `a` at places between them (Catmull-Rom)."""
    base = np.floor(at).astype(int)
    t = (at - base)[:, None]
    weights = ((-t + 2 * t ** 2 - t ** 3) / 2, (2 - 5 * t ** 2 + 3 * t ** 3) / 2, (t + 4 * t ** 2 - 3 * t ** 3) / 2, (t ** 3 - t ** 2) / 2)
    return sum(w * a[(base + i - 1).clip(0, len(a) - 1)] for i, w in enumerate(weights))


def _faces(archive):
    with archive.open(_FUUN) as f:
        d = f.read()
    font = next(x for kind, x, _ in unity._objects(d) if kind == 128)
    start = re.search(rb"\x00\x01\x00\x00\x00[\x05-\x20].{6}FFTM", font, re.S).start()
    parts = [n for n in bundles(archive) if n.startswith(_POP)]
    return {"fuun": Outlines(font[start:]), "pop": Sheet(b"".join(archive.read(n) for n in parts))}


def _ink(name, picture):
    """How much of each pixel is the letter itself, without what is around it."""
    light, seen = picture[..., :3].max(-1) / 255, picture[..., 3] / 255
    if name == "gc44":
        return light * seen
    dark = seen * (1 - light)
    return ((dark - .35) / .5).clip(0, 1) if name == "subfont" else (dark / (1 - 0x22 / 255)).clip(0, 1)


def _near(a, b):
    a, b = a - a.mean(), b - b.mean()
    return float((a * b).sum() / max(np.sqrt((a * a).sum() * (b * b).sum()), 1e-6))


def _spot(face, letter, ink):
    """Where the letter fits best on the disc's, in eighths of a pixel: x, y, width, height."""
    rows, columns = np.nonzero(ink.max(1) > .3)[0], np.nonzero(ink.max(0) > .3)[0]
    if not len(rows):
        return None
    height, width = ink.shape
    seen = {}

    def like(box):
        x0, y0, x1, y1 = box
        if not (0 <= x0 < x1 - 3 and 0 <= y0 < y1 - 3 and x1 <= width * 8 and y1 <= height * 8):
            return -1
        if box not in seen:
            shape = face.draw(letter, x1 - x0, y1 - y0)
            if shape is None:
                return None
            whole = np.zeros((height * 8, width * 8))
            whole[y0:y1, x0:x1] = shape
            seen[box] = _near(whole.reshape(height, 8, width, 8).mean((1, 3)), ink)
        return seen[box]
    # Its first and last pixels may be hardly covered: begin a little inside, and move side by side from there.
    best = tuple(int(v) for v in (columns[0] * 8 + 2, rows[0] * 8 + 2, columns[-1] * 8 + 6, rows[-1] * 8 + 6))
    if like(best) is None:
        return None
    for step in (4, 2, 1):
        moved = True
        while moved:
            moved = False
            for d in ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1), (1, 0, 1, 0), (0, 1, 0, 1)):
                for s in (step, -step):
                    other = tuple(b + s * k for b, k in zip(best, d))
                    if like(other) > like(best) + 1e-4:
                        best, moved = other, True
    return [best[0], best[1], best[2] - best[0], best[3] - best[1]], like(best)


def _search(job):
    path, name, letter, ink = job
    global _open
    if "_open" not in globals():
        with zipfile.ZipFile(path) as archive:
            _open = _faces(archive)
    return _spot(_open[FONTS[name][1]], letter, ink)


def learn(archive, old, tell):
    """{"": {file: {letter: [x, y, width, height] in its cell, in eighths of a pixel}}}"""
    jobs = []
    for file, t in old.items():
        w, h = t["cell"]
        for c, (x, y) in sorted(t["cells"].items()):
            if 32 < c < 127 or c > 255:
                jobs.append((file, (archive.filename, t["name"], c, _ink(t["name"], t["picture"][y:y + h, x:x + w].astype(float)))))
    places, likes = {file: {} for file in old}, {file: [] for file in old}
    with ProcessPoolExecutor(max(1, min(8, (os.cpu_count() or 2) // 2))) as pool:
        for i, ((file, job), spot) in enumerate(zip(jobs, pool.map(_search, [j for _, j in jobs], chunksize=4))):
            if spot:
                places[file][str(job[2])] = spot[0]
                likes[file].append((round(spot[1], 2), chr(job[2])))
            tell((i + 1) / len(jobs))
    for file, t in old.items():
        print("  %s: %d letters, least alike: %s" % (t["file"], len(likes[file]), sorted(likes[file])[:12]))
    return {"": places}


def _distance(on, scale):
    """From every point to the nearest that is on, in the disc's pixels."""
    h, w = on.shape
    out = np.full((h, w), 1e6)
    y, x = np.arange(h), np.arange(w)
    for i in range(w):
        rows = np.nonzero(on[:, i])[0]
        if len(rows):
            after = np.searchsorted(rows, y)
            out[:, i] = np.minimum(abs(y - rows[after.clip(0, len(rows) - 1)]), abs(y - rows[(after - 1).clip(0)])) ** 2
    return np.sqrt((out[:, None, :] + (x[:, None] - x) ** 2).min(-1)) / scale


def _over(under, colour, share):
    """Colours count by how visible they are."""
    share = share[..., None]
    return np.concatenate([np.array(colour) * share, share], -1) + under * (1 - share)


def _letter(shape, around, scale):
    """The letter with what is around it, as RGBA with its colours multiplied by how visible they are."""
    kind, size = around
    out = np.zeros((*shape.shape, 4))

    def edge(on, at):
        return ((at - _distance(on > .5, scale)) * scale / 2 + .5).clip(0, 1)
    if kind == "outline":
        return _over(_over(out, (245, 245, 245), edge(shape, size)), (34, 34, 34), shape)
    if kind == "glow":
        glow = np.interp(_distance(shape > .5, scale), np.arange(len(size)) / 2, size)
        return _over(_over(out, (0, 0, 0), glow), (244, 244, 244), shape)

    def moved(x, y):
        x, y = round(x * scale), round(y * scale)
        whole = np.pad(shape, 2 * scale)
        return whole[2 * scale - y:, 2 * scale - x:][:shape.shape[0], :shape.shape[1]]
    out = _over(out, (252, 246, 224), .55 * moved(.8, 1.6))
    return _over(_over(out, (109, 90, 20), .68 * edge(moved(-.25, -.3), .5)), (28, 12, 12), shape)


def _ramp(t):
    """The palette goes from clear over the outline to the ink. A table that gives for a colour its place on that way, 0 to 255,
    by its brightness (by how visible it is) and how visible it is, both 0 to 128."""
    halves = np.frombuffer(t["palette"], np.uint8).reshape(2, 16, 2).astype(float)
    at = np.arange(256) / 17
    light = np.interp(at, np.arange(16), halves[0, :, 1]) / 255
    seen = np.interp(at, np.arange(16), halves[1, :, 0]) / 255
    grid = np.arange(129) / 128
    far = (grid[:, None, None] - light * seen) ** 2 + (grid[None, :, None] - seen) ** 2
    return far.argmin(-1).astype(np.uint8)


def _draw(t, places, faces, threads):
    """The new sheet as RGBA."""
    scale, face, around = FONTS[t["name"]]
    fine, (w, h) = scale * FINE, t["cell"]
    old = t["picture"].astype(float)
    old[..., :3] *= old[..., 3:] / 255
    # As the game would show it: straight lines between the pixels.
    across, down = ((np.arange(n * scale) + .5) / scale - .5 for n in (t["width"], t["height"]))

    def straight(a, at):
        base = np.floor(at).astype(int)
        share = (at - base).reshape(-1, *[1] * (a.ndim - 1))
        return a[base.clip(0, len(a) - 1)] * (1 - share) + a[(base + 1).clip(0, len(a) - 1)] * share
    out = straight(straight(old, down).swapaxes(0, 1), across).swapaxes(0, 1)

    def one(item):
        letter, (x, y, width, height) = int(item[0]), (round(v * fine / 8) for v in item[1])
        shape = np.zeros((h * fine, w * fine))
        shape[y:y + height, x:x + width] = faces[face].draw(letter, width, height)[:h * fine - y, :w * fine - x]
        new = _letter(shape, around, fine).reshape(h * scale, FINE, w * scale, FINE, 4).mean((1, 3))
        new[..., 3] *= 255
        x, y = (v * scale for v in t["cells"][letter])
        out[y:y + h * scale, x:x + w * scale] = new
    with ThreadPoolExecutor(threads) as pool:
        for _ in pool.map(one, places.items()):
            pass
    out[..., :3] /= np.maximum(out[..., 3:] / 255, 1e-3)
    return out.clip(0, 255)


def make(archive, old, looks, out, threads, tell):
    """Writes the files; returns how many letter sheets were replaced."""
    folder = os.path.join(out, "fonts")
    os.makedirs(folder, exist_ok=True)
    for f in os.listdir(folder):
        if f.startswith("tex1_") and f.endswith(".dds"):
            os.remove(os.path.join(folder, f))
    faces, places = _faces(archive), {f: p for f, p in looks[""].items() if f in old}
    for i, (file, place) in enumerate(places.items()):
        t = old[file]
        steps = menus._levels(_draw(t, place, faces, threads))
        if t["name"] == "subfont":              # always in its own colours; two pictures, as for the menus
            files = {name: [s[..., c] for s in steps] for name, c in zip(t["files"], ((0, 0, 0, 1), (2, 2, 2, 3)))}
        else:                                   # in many colours: a picture of places on the palette, for all of them
            table, files = _ramp(t), {}
            ramps = [table[tuple(np.rint(v / 255 * 128).astype(int) for v in (s[..., 0] * (s[..., 3] / 255), s[..., 3]))] for s in steps]
            files[re.sub(r"_[0-9a-f]{16}_8$", "_ramp_8", file)] = [np.repeat(r[..., None], 4, -1) for r in ramps]
        for name, levels in files.items():
            with open(os.path.join(folder, name + ".dds"), "wb") as f:
                f.write(crop.dds(levels))
        tell((i + 1) / len(places))
    return {"": len(places)}
