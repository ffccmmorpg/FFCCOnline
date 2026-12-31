"""New looks for the players: the remaster's fifth look of every people, and the characters its crystals turn you into.

The disc's game knows its own model files only, so the remaster's models are written as such files: skeleton, skin, faces that
blink, fur, polished metal and hair that swings. What moves them are the disc's own movements, which find bones by name."""
import os, re, struct, zipfile
from concurrent.futures import ProcessPoolExecutor

import numpy as np

from . import astc, crop, disc, etc2, unity

FIFTH = tuple(range(104, 805, 100))
MIMICS = (110, 111, 120, 121, 130, 140, 150, 210, 211, 220, 310, 311, 320, 321, 322, 323, 324, 330, 340, 350, 410, 510, 511,
          610, 611, 710, 711, 720, 810, 820, 821, 830, 840, 850, 860)
MIRROR = np.diag([-1, 1, 1, 1.0])                # the remaster's world is the disc's in a mirror
FOLDER = "looks"


# ---- the remaster's side: Unity 2018.4
def _align(r):
    r.p = (r.p + 3) & ~3


def _skip(r, size):
    count = r.get()
    r.p += count * size


def _packed(r, floats):
    count = r.get()
    span, start = r.get("2f") if floats else (0, 0)
    size = r.get()
    data = np.frombuffer(r.x, "u1", size, r.p)
    r.p += size
    _align(r)
    bits = r.get("B")
    _align(r)
    if not count or not bits:
        return np.full(count, start) if floats else np.zeros(count, int)
    whole = np.unpackbits(data, bitorder="little")[:count * bits].reshape(count, bits).astype(np.int64) @ (1 << np.arange(bits, dtype=np.int64))
    return whole * (span / ((1 << bits) - 1)) + start if floats else whole


def _compressed(r):
    places, uvs, normals, _ = (_packed(r, True) for _ in range(4))
    weights, signs, _ = (_packed(r, False) for _ in range(3))
    _packed(r, True)
    bones, triangles = _packed(r, False), _packed(r, False)
    layout = r.get()
    places = places.reshape(-1, 3)
    n = len(places)
    xy = normals.reshape(-1, 2)
    directions = np.c_[xy, np.sqrt(np.maximum(1 - (xy ** 2).sum(1), 0))]
    directions /= np.linalg.norm(directions, axis=1)[:, None]
    directions[:, 2] *= np.where(signs > 0, 1, -1)
    if layout & 3 and layout & 4 and layout & 3 != 1:
        raise unity.BadBundle("an unknown kind of mesh")
    share, joint = np.zeros((n, 4)), np.zeros((n, 4), int)
    vertex = place = total = at = 0
    for w in weights:                            # up to four that add up to 31; the last one is left out if it is the fourth
        share[vertex, place], joint[vertex, place] = w / 31, bones[at]
        at, total, place = at + 1, total + w, place + 1
        if total >= 31:
            vertex, place, total = vertex + 1, 0, 0
        elif place == 3:
            share[vertex, 3], joint[vertex, 3] = (31 - total) / 31, bones[at]
            at, vertex, place, total = at + 1, vertex + 1, 0, 0
    if vertex != n:
        raise unity.BadBundle("a mesh whose bones do not add up")
    return places, directions, uvs[:2 * n].reshape(n, 2), share, joint, triangles


def _plain(r, x, inside):
    size = r.get()
    kind = "<u2" if r.wide == 0 else "<u4"
    triangles = np.frombuffer(x, kind, size // (2 if r.wide == 0 else 4), r.p).astype(int)
    r.p += size
    _align(r)
    count = r.get()
    channels = [r.get("4B") for _ in range(r.get())]
    size = r.get()
    data = x[r.p:r.p + size]
    if not size:                                 # kept beside the mesh
        at = x.rindex(b"archive:/")
        start, size, length = struct.unpack_from("<III", x, at - 12)
        data = inside[x[at:at + length].decode().split("/")[-1]][start:start + size]
    sizes, kinds = {0: 4, 1: 2, 2: 1, 3: 1, 4: 2, 5: 2, 6: 1, 7: 1, 8: 2, 9: 2, 10: 4, 11: 4}, {0: "<f4", 1: "<f2", 2: "u1", 6: "u1", 8: "<u2", 10: "<u4", 11: "<i4"}
    strides, starts, at = {}, {}, 0
    for stream, offset, kind, width in channels:
        if width & 15:
            strides[stream] = max(strides.get(stream, 0), offset + sizes[kind] * (width & 15))
    for stream in sorted(strides):
        strides[stream], starts[stream] = (strides[stream] + 3) & ~3, at
        at = (at + strides[stream] * count + 15) & ~15

    def channel(number):
        stream, offset, kind, width = channels[number]
        width &= 15
        rows = np.frombuffer(data, "u1", strides[stream] * count, starts[stream]).reshape(count, strides[stream])
        a = np.ascontiguousarray(rows[:, offset:offset + sizes[kind] * width]).view(kinds[kind]).reshape(count, width)
        return a / 255.0 if kind == 2 else a
    return channel(0), channel(1), channel(4), channel(12), channel(13).astype(int), triangles


def _mesh(x, inside):
    r = unity._Reader(x)
    name = r.text()
    parts = [r.get("6I6f")[:2] for _ in range(r.get())]
    _skip(r, 40)
    _skip(r, 12)
    for _ in range(r.get()):
        r.text()
        r.get("Iii")
    _skip(r, 4)
    _skip(r, 64)
    _skip(r, 4)
    r.get()
    compressed = r.get("4B")[0]
    _align(r)
    r.wide = r.get("i")
    if compressed:
        _skip(r, 1)
        _align(r)
        r.get()
        _skip(r, 4)
        _skip(r, 1)
        _align(r)
        places, directions, uv, share, joint, triangles = _compressed(r)
    else:
        places, directions, uv, share, joint, triangles = _plain(r, x, inside)
    return {"name": name, "places": places * [-1, 1, 1], "directions": directions * [-1, 1, 1], "uv": uv * [1, -1] + [0, 1],
            "share": share, "joint": joint, "parts": [triangles[start // (4 if r.wide else 2):][:count].reshape(-1, 3)[:, ::-1] for start, count in parts]}


def _turn(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)], [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def _slots(x, textures):
    """Which picture is behind which name of a material (_MainTex, _Height, _TextureSample0)."""
    out = {}
    for m in re.finditer(rb"_[A-Za-z0-9]+", x):
        end = (m.end() + 3) & ~3
        if m.start() >= 4 and struct.unpack_from("<I", x, m.start() - 4)[0] == len(m.group()) and end + 12 <= len(x):
            file, number = struct.unpack_from("<iq", x, end)
            if file == 0 and number in textures:
                out[m.group().decode()] = textures[number]
    return out


class Model:
    """A character of the remaster: bones {name: (parent, place in the world)}, meshes, pictures and what swings."""

    def __init__(self, archive, name):
        bundle = archive.read("assets/Android/" + name)
        inside = unity.files(bundle)
        things, moves, skins, meshes, materials, textures = {}, {}, [], {}, {}, {}
        self.name, self.swing = name, None
        for file, data in inside.items():
            if file.endswith((".resS", ".resource")):
                continue
            for kind, x, number in unity._objects(data):
                if kind == 1:
                    r = unity._Reader(x)
                    r.p = 8 + r.get() * 12
                    things[number] = r.text()
                elif kind == 4:
                    v, count = struct.unpack_from("<10f", x, 12), struct.unpack_from("<i", x, 52)[0]
                    m = np.eye(4)
                    m[:3, :3], m[:3, 3] = _turn(v[:4]) * np.array(v[7:10]), v[4:7]
                    moves[number] = (struct.unpack_from("<q", x, 4)[0], struct.unpack_from("<q", x, 60 + count * 12)[0], m)
                elif kind == 21:
                    materials[number] = x
                elif kind == 28:
                    textures[number] = unity._Reader(x).text()
                elif kind == 43:
                    meshes[number] = _mesh(x, inside)
                elif kind == 114 and (name + "_dyn").encode() in x[:64]:
                    self.swing = x
                elif kind == 137:
                    skins.append(x)
        worlds = {}

        def world(n):
            if n not in worlds:
                worlds[n] = (world(moves[n][1]) if moves[n][1] in moves else np.eye(4)) @ moves[n][2]
            return worlds[n]
        self.bones = {things[t[0]]: (things[moves[t[1]][0]] if t[1] in moves else None, MIRROR @ world(n) @ MIRROR) for n, t in moves.items()}
        self.meshes = []
        for x in skins:
            for number, mesh in meshes.items():
                at = x.find(struct.pack("<iq", 0, number))
                if at < 0:
                    continue
                count = struct.unpack_from("<i", x, at + 12)[0]
                mesh["bones"] = [things[moves[struct.unpack_from("<iq", x, at + 16 + 12 * i)[1]][0]] for i in range(count)]
                used = sorted((x.find(struct.pack("<iq", 0, m)), m) for m in materials if struct.pack("<iq", 0, m) in x)
                mesh["materials"] = [_slots(materials[m], textures) for _, m in used]
                self.meshes.append(mesh)
                break
        self._stored = {t[0]: t for t in unity.textures(bundle)}
        self._pictures = {}

    def picture(self, name):
        """Rows from top to bottom, as the disc has them."""
        if name not in self._pictures:
            _, w, h, kind, data = self._stored[name]
            self._pictures[name] = astc.decode(data, w, h, unity.ASTC[kind], unity.ASTC[kind])[::-1].astype(float)
        return self._pictures[name]


# ---- the disc's side: a tree of chunks
_FOLDERS = {"CHM", "MSET", "MATL", "MSST", "MESH", "SKIN", "DLHD", "NSET", "DGRP", "DYN", "TAST", "TANM", "SEQ", "TEX", "SCEN", "TSET", "TXTR", "CHD"}


def read(b, p=0, end=None, inside=""):
    end, out = len(b) if end is None else end, []
    while p + 16 <= end and b[p:p + 4].strip(b"\0 "):
        tag = b[p:p + 4].decode("latin1").strip()
        size, a, v = struct.unpack_from(">III", b, p + 4)
        folder = tag in _FOLDERS or (tag == "NODE" and inside == "NSET")
        out.append([tag, a, v, read(b, p + 16, p + 16 + size, tag) if folder else b[p + 16:p + 16 + size]])
        p += 16 + ((size + 15) & ~15)
    return out


def write(chunks, at=0):
    out = b""
    for tag, a, v, x in chunks:
        place = at + len(out) + 16
        if tag == "DLST":                        # the drawing commands start at a multiple of 32
            x = struct.pack(">H", x[0]) + bytes(-(place + 2) % 32) + x[1]
        data = write(x, place) if isinstance(x, list) else x
        out += tag.ljust(4).encode() + struct.pack(">III", len(data), a, v) + data + bytes(-len(data) % 16)
    return out if at else out + bytes(-len(out) % 32)


def get(chunks, tag):
    return next((c for c in chunks if c[0] == tag), None)


def every(chunks, tag):
    return [c for c in chunks if c[0] == tag]


def text(b):
    return b.split(b"\0")[0].decode("latin1")


def _word(s):
    return s.encode() + b"\0"


def _nodes(tree):
    out = []
    for n in every(get(tree[0][3], "NSET")[3], "NODE"):
        m = np.eye(4)
        m[:3] = np.frombuffer(get(n[3], "TFRM")[3], ">f4", 12).reshape(3, 4)
        parent = struct.unpack(">i", get(n[3], "INFO")[3][:4])[0]
        out.append({"name": text(get(n[3], "NAME")[3]), "parent": out[parent]["name"] if parent >= 0 else None,
                    "world": m if parent < 0 else out[parent]["world"] @ m, "raw": n})
    return out


# ---- pictures
def _fit(picture, w, h):
    """Smaller, colours weighed by how visible they are."""
    height, width = picture.shape[:2]
    if (width, height) == (w, h):
        return picture
    if width < w or height < h:
        return picture[np.arange(h) * height // h][:, np.arange(w) * width // w]
    a = picture.reshape(h, height // h, w, width // w, 4)
    seen = a[..., 3:]
    colour = (a[..., :3] * seen).sum((1, 3)) / np.maximum(seen.sum((1, 3)), 1)
    return np.dstack([np.where(seen.sum((1, 3)) > 0, colour, a[..., :3].mean((1, 3))), seen.mean((1, 3))])


def _s3tc(picture):
    """The GameCube's S3TC: tiles of 8 x 8 with four blocks each."""
    h, w = picture.shape[:2]
    b = picture.reshape(h // 8, 2, 4, w // 8, 2, 4, 4).transpose(0, 3, 1, 4, 2, 5, 6).reshape(-1, 16, 4)
    colour, solid = b[..., :3], b[..., 3] > 127
    weight = solid[..., None] * 1.0
    middle = (colour * weight).sum(1) / np.maximum(weight.sum(1), 1)
    away = (colour - middle[:, None]) * weight
    spread, axis = np.einsum("nij,nik->njk", away, away), np.ones((len(b), 3))
    for _ in range(8):
        axis = np.einsum("njk,nk->nj", spread, axis) + 1e-9
        axis /= np.linalg.norm(axis, axis=1)[:, None]
    along = (away * axis[:, None]).sum(-1)
    high, low = np.where(solid, along, -1e9).max(1), np.where(solid, along, 1e9).min(1)
    high[~solid.any(1)] = low[~solid.any(1)] = 0

    def pack(x):
        x = np.clip(x, 0, 255)
        return (np.rint(x[:, 0] * 31 / 255).astype(int) << 11) | (np.rint(x[:, 1] * 63 / 255).astype(int) << 5) | np.rint(x[:, 2] * 31 / 255).astype(int)

    def unpack(q):
        return np.c_[(q >> 11) * 255 / 31, (q >> 5 & 63) * 255 / 63, (q & 31) * 255 / 31]
    one, two, full = pack(middle + axis * high[:, None]), pack(middle + axis * low[:, None]), solid.all(1)
    a, z = np.where(full, np.maximum(one, two), np.minimum(one, two)), np.where(full, np.minimum(one, two), np.maximum(one, two))
    same = full & (a == z)
    z, a = np.where(same & (z > 0), z - 1, z), np.where(same & (a == 0), 1, a)
    ca, cz, four = unpack(a), unpack(z), (a > z)[:, None]
    table = np.stack([ca, cz, np.where(four, (2 * ca + cz) / 3, (ca + cz) / 2), np.where(four, (ca + 2 * cz) / 3, 1e5)], 1)
    pick = np.where(solid, ((colour[:, :, None] - table[:, None]) ** 2).sum(-1).argmin(-1), 3)
    out = np.zeros(len(b), dtype=[("a", ">u2"), ("z", ">u2"), ("bits", ">u4")])
    out["a"], out["z"], out["bits"] = a, z, (pick.astype(np.uint32) << (30 - 2 * np.arange(16, dtype=np.uint32))).sum(1)
    return out.tobytes()


def _grey4(picture):
    """Four bits of brightness, tiles of 8 x 8."""
    h, w = picture.shape[:2]
    v = np.clip(np.rint(picture[..., :3].mean(-1) / 17), 0, 15).astype("u1").reshape(h // 8, 8, w // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 2)
    return (v[:, 0] << 4 | v[:, 1]).tobytes()


class Pictures:
    """The model's texture file, and the same pictures as sharp as the remaster has them for the texture replacements."""

    def __init__(self, model):
        self.model, self.made, self.sharp = model, {}, {}

    def __call__(self, key, w, h, kind, picture=None):
        """The number of a picture; kind 6: S3TC, 5: grey, 7: a level surface for polished metal."""
        if key not in self.made:
            if kind == 7:
                data = b"\x80" * (w * h * 2)
            else:
                data = _s3tc(_fit(picture, w, h)) if kind == 6 else _grey4(_fit(picture, w, h))
                if kind == 6 and picture.shape[0] > h:
                    self.sharp[disc.file_name({"format": disc.CMPR, "width": w, "height": h, "raw": data, "name": key})] = picture
            self.made[key] = (len(self.made), w, h, kind, data)
        return self.made[key][0]

    def body(self, name):
        picture = self.model.picture(name)
        return self(name, min(256, picture.shape[1]), min(256, picture.shape[0]), 6, picture)

    def grey(self, name):
        return self(name, 128, 128, 5, self.model.picture(name))

    def level(self):
        return self("level", 8, 8, 7)

    def face(self, name, eyes):
        """The disc's sheet: four rows; two columns of eyes, one of mouths. Returns its number and what its places are to be multiplied by."""
        p = self.model.picture(name)
        side = p.shape[0]
        if side == 128:                          # two rows only, and these keep smiling: always the first one
            p, times = np.tile(p[:64], (4, 2, 1)), (0.5, 0.5)
        elif not eyes:
            p, times = p[:, :side // 4], (4, 1)
        else:
            columns = [p[:, i * side // 4:(i + 1) * side // 4] for i in range(4)]
            used = [c[..., :3].reshape(4, -1, 3).std(1).mean() > 6 for c in columns]
            if used[2]:                          # each eye has its own: both looks in the same two columns
                times = (1, 1)
            else:
                p, times = np.hstack([columns[0], columns[1] if used[1] and self._full(columns[1]) else columns[0]]), (2, 1)
        w = 32 if not eyes else 256 if times == (1, 1) else 128
        return self(name, w, 256 if eyes else 128, 6, p), times

    @staticmethod
    def _full(column):
        """Some sheets have a second column with a single picture in it."""
        rows = column[..., :3].reshape(4, -1, 3).std(1).mean(1)
        return rows.min() > 6

    def file(self):
        rows = []
        for key, (_, w, h, kind, data) in self.made.items():
            rows.append(["TXTR", 0, 0, [["NAME", 0, 0, _word(key)], ["FMT", 0, 0, bytes([kind, 1, 1, 0, 0, 0, 0, 0])], ["SIZE", 0, 0, struct.pack(">II", w, h)], ["IMAG", 0, 0, data]]])
        return rows


# ---- the model file
def _strips(triangles):
    """Triangle strips, and the corners of the triangles left over."""
    edges, left, out, loose = {}, set(range(len(triangles))), [], []
    for i, t in enumerate(triangles):
        for j in range(3):
            edges.setdefault((t[j], t[(j + 1) % 3]), []).append(i)
    for i in range(len(triangles)):
        if i not in left:
            continue
        best = None
        for turn in range(3):
            t = triangles[i]
            strip, taken = list(t[turn:] + t[:turn]), {i}
            while True:                          # every second triangle runs the other way round
                a, b = (strip[-1], strip[-2]) if len(strip) % 2 else (strip[-2], strip[-1])
                k = next((q for q in edges.get((a, b), ()) if q in left and q not in taken), None)
                if k is None:
                    break
                taken.add(k)
                t2 = triangles[k]
                strip.append(next(v for j, v in enumerate(t2) if (t2[j - 2], t2[j - 1]) == (a, b)))
            if best is None or len(strip) > len(best[0]):
                best = strip, taken
        left -= best[1]
        if len(best[0]) == 3:
            loose += best[0]
        else:
            out.append(best[0])
    return out, loose


def _different(a):
    values, places = np.unique(a, axis=0, return_inverse=True)
    return values, places.reshape(-1)


class Materials:
    def __init__(self, pictures):
        self.pictures, self.chunks, self.numbers, self.sheets = pictures, [], {}, {}

    def __call__(self, key, name, textures, more=()):
        if key not in self.numbers:
            self.numbers[key] = len(self.chunks)
            n = len(textures)
            self.chunks.append(["MATL", 0, 0, [["TIDX", n, 0, struct.pack(">%dI" % n, *textures)], ["NAME", 0, 0, _word(name)],
                                               ["ATRB", n, 0, bytes.fromhex("0000000004010000ffff000000000000")], *more]])
        return self.numbers[key]

    def plain(self, picture):
        return self((picture,), "pic%d" % len(self.chunks), [self.pictures.body(picture)])

    def fur(self, picture, mask):
        return self((picture, mask), "fur%d" % len(self.chunks), [self.pictures.body(picture)],
                    [["FUR", 0, 0, struct.pack(">H14x", self.pictures.grey(mask))]])

    def metal(self, picture, shine):
        colour = b"\x76\x71\x65\0"
        return self((picture, shine, "metal"), "metal%d" % len(self.chunks), [self.pictures.body(picture)],
                    [["BUMP", 0, 1, bytes((1, 0, 0, 0)) + struct.pack(">4H3f", self.pictures.level(), 0xFFFF, 0xFFFF, self.pictures.grey(shine), 1, 1, 0) + colour]])

    def face(self, below, sheet):
        eyes = "_e" in sheet
        number, times = self.pictures.face(sheet, eyes)
        self.sheets["e" if eyes else "m"] = times
        return self((sheet,), "eyes" if eyes else "mouth", [self.pictures.body(below), number]), times


def _tangents(places, uv, triangles, corners):
    """For every corner the ways in which its picture runs across and down."""
    across, down = np.zeros_like(places), np.zeros_like(places)
    a, b, c = (triangles[:, i] for i in range(3))
    p, q, s, t = places[b] - places[a], places[c] - places[a], uv[b] - uv[a], uv[c] - uv[a]
    size = s[:, 0] * t[:, 1] - t[:, 0] * s[:, 1]
    size = np.where(np.abs(size) < 1e-9, 1e-9, size)[:, None]
    for i in (a, b, c):
        np.add.at(across, i, (p * t[:, 1:] - q * s[:, 1:]) / size)
        np.add.at(down, i, (q * s[:, :1] - p * t[:, :1]) / size)
    out = []
    for v in (across, down):
        v = v - corners * (v * corners).sum(1)[:, None]
        length = np.linalg.norm(v, axis=1)[:, None]
        out.append(np.where(length > 1e-6, v / np.maximum(length, 1e-6), [1.0, 0, 0]))
    return out


def _skeleton(model, tree, template):
    """The disc's bones for this people, at this one's places, with its own swinging parts. Returns them parents first."""
    old, bones = _nodes(tree), model.bones
    r = unity._Reader(model.swing)
    r.p = 28
    r.text()
    groups = [r.get("3f2i2fi2f") for _ in range(r.get())]
    swinging = {}
    for _ in range(r.get()):
        name = r.text()
        swinging[name] = r.get("if")
    swinging = {name: v for name, v in swinging.items() if name in bones}
    fixed = ("obj", "kage", template, "kao_" + template)
    gone = {n["name"] for n in old if n["name"].startswith("d_") and n["name"] not in swinging}

    def rename(name):
        return name and name.replace(template, model.name)
    nodes = []
    for n in old:
        if n["name"] in gone:
            continue
        parent = n["parent"]
        while parent in gone:
            parent = next(o["parent"] for o in old if o["name"] == parent)
        own = n["name"] in bones and not n["name"].startswith(fixed)
        if own and np.abs(bones[n["name"]][1] - n["world"]).max() < 0.02:
            own = False
        nodes.append({"name": rename(n["name"]), "parent": rename(parent), "world": bones[n["name"]][1] if own else n["world"], "raw": n["raw"][3], "to": None})
    have = {n["name"]: n for n in nodes}
    for name in swinging:
        if name in have:
            continue
        parent = first = bones[name][0]
        while parent not in have:
            parent = bones[parent][0]
        nodes.append({"name": name, "parent": parent, "world": bones[name][1], "raw": None, "to": first if first != parent else name})
        have[name] = nodes[-1]
    children, order = {}, []
    for n in nodes:
        children.setdefault(n["parent"], []).append(n)

    def walk(n):
        order.append(n)
        for child in children.get(n["name"], ()):
            walk(child)
    walk(children[None][0])
    at = {n["name"]: i for i, n in enumerate(order)}
    bank, chunks = [], []
    for n in order:
        mine = children.get(n["name"], ())
        above = np.eye(4) if n["parent"] is None else have[n["parent"]]["world"]
        local = (np.linalg.inv(above) @ n["world"])[:3].astype(">f4")
        head = (at[n["parent"]] if n["parent"] else -1, len(mine), len(bank) * 2)
        if n["raw"] is None:
            inner = [["INFO", 0, 0, struct.pack(">4i", *head, 1)], ["NAME", 0, 0, _word(n["name"])], ["NAM2", 0, 0, _word(n["to"])],
                     ["TFRM", 0, 0, local.tobytes()], ["BINF", 0, 0, struct.pack(">If8x", 2, swinging[n["name"]][1])]]
        else:
            inner, flag = [], struct.unpack(">i", get(n["raw"], "INFO")[3][12:16])[0]
            if n["name"] in swinging and get(n["raw"], "NAM2"):
                flag = 1
            for tag, a, v, x in n["raw"]:
                if tag == "DYN":
                    continue
                if tag == "INFO":
                    x = struct.pack(">4i", *head, flag)
                elif tag == "NAME":
                    x = _word(n["name"])
                elif tag == "TFRM" and np.abs(np.frombuffer(x, ">f4", 12).reshape(3, 4) - local).max() > 1e-4:
                    x = local.tobytes() + x[48:]
                inner.append([tag, a, v, x])
        bank += [at[c["name"]] for c in mine]
        chunks.append(["NODE", 2, 0, inner])
    hair = [["DYN", 0, 0, [["PARM", 0, 0, struct.pack(">3f2I4f12x", g[0], g[1], g[2], g[4], g[7], g[5], g[6], g[8], g[9])]]] for g in groups]
    parts = [c for name, (group, _) in swinging.items() for c in (["NAME", 0, 0, _word(name)], ["DYN", 0, 0, [["PARM", 0, 0, struct.pack(">I12x", group)]]])]
    return order, at, chunks, bank, [["CHD", 0, 0, [["DGRP", len(groups), 0, hair], ["NSET", 0, 0, parts]]]]


def _skin(raw, name, node, meshes, model, at, bones, materials, direction):
    """One mesh of the disc's out of one or more of the remaster's."""
    places, corners, uvs, influences, drawn, start = [], [], [], [], [], 0
    for mesh in meshes:
        for share, joint in zip(mesh["share"], mesh["joint"]):
            on = {}
            for w, j in zip(share, joint):
                if w > 0:
                    bone = mesh["bones"][j]
                    while bone not in at:
                        bone = model.bones[bone][0]
                    on[at[bone]] = on.get(at[bone], 0) + w
            two = sorted(on.items(), key=lambda q: -q[1])[:2]
            total = sum(w for _, w in two)
            influences.append((two[0][0], -1, 4096) if len(two) < 2 or two[1][1] / total < 0.02 else (two[0][0], two[1][0], round(two[0][1] / total * 4096)))
        places.append(mesh["places"])
        corners.append(mesh["directions"])
        uvs.append(mesh["uv"])
        for triangles, material in zip(mesh["parts"], mesh["materials"]):
            drawn.append((triangles + start, material, mesh["name"].startswith("fur")))
        start += len(mesh["places"])
    places, corners, uvs = np.vstack(places), np.vstack(corners), np.vstack(uvs)
    corners = corners / np.maximum(np.linalg.norm(corners, axis=1), 1e-6)[:, None]

    # What is drawn with which material; polished parts apart from the others.
    work, body = [], next((m["_MainTex"] for _, m, fur in drawn if not fur and not re.search("_[em](_|$)", m["_MainTex"])), None)
    for triangles, material, fur in drawn:
        picture = material["_MainTex"]
        triangles = triangles[[len(set(t)) == 3 for t in triangles.tolist()]]
        if re.search("_[em](_|$)", picture):
            number, times = materials.face(body or picture, picture)
            work.append((number, triangles, "face", times))
        elif fur and "_Height" in material:
            work.append((materials.fur(picture, material["_Height"]), triangles, "", None))
        elif "_TextureSample0" in material:
            shine = model.picture(material["_TextureSample0"])[..., :3].mean(-1)
            middle = uvs[triangles].mean(1) % 1
            polished = np.max([shine[(q[:, 1] % 1 * shine.shape[0]).astype(int), (q[:, 0] % 1 * shine.shape[1]).astype(int)]
                               for q in (middle, *(0.5 * middle + 0.5 * (uvs[triangles[:, i]] % 1) for i in range(3)))], axis=0) > 24
            if (~polished).any():
                work.append((materials.plain(picture), triangles[~polished], "", None))
            if polished.any():
                work.append((materials.metal(picture, material["_TextureSample0"]), triangles[polished], "metal", None))
        else:
            work.append((materials.plain(picture), triangles, "", None))

    whole = np.rint((places - node[:3, 3]) * 256).astype(int)
    influences = np.array(influences)
    vertices, vertex = _different(np.c_[influences[:, 1] >= 0, influences, whole])
    used_metal = np.unique(np.concatenate([t.reshape(-1) for _, t, how, _ in work if how == "metal"] or [np.zeros(0, int)]))
    table, owner, metal_at = [], [], {}
    if len(used_metal):
        metal = np.concatenate([t for _, t, how, _ in work if how == "metal"])
        across, down = _tangents(places, uvs, metal, corners)
        three = np.rint(np.hstack([corners, across, down])[used_metal] * direction).astype(int)
        rows, row = _different(np.c_[vertex[used_metal], three])
        metal_at = dict(zip(used_metal.tolist(), row.tolist()))
        table, owner = [rows[:, 1:].reshape(-1, 3)], [(v, i * 3) for i, v in enumerate(rows[:, 0].tolist())]
    triples = len(owner)
    rows, normal = _different(np.c_[vertex, np.rint(corners * direction).astype(int)])
    owner += [(v, triples * 3 + i) for i, v in enumerate(rows[:, 0].tolist())]
    normal = normal + triples * 3
    table = np.vstack([*table, rows[:, 1:]])
    uv_table, uv_at = _different(np.rint(uvs * 4096).astype(int))
    slots = sorted({b for v in vertices for b in v[1:3] if b >= 0})
    slot, by_vertex = {b: i for i, b in enumerate(slots)}, {}
    for v, i in owner:
        by_vertex.setdefault(v, []).append(i)
    one = two = b""
    for i, v in enumerate(vertices.tolist()):
        mine = by_vertex.get(i, [])
        tail = struct.pack(">%dH" % (len(mine) + 2), i, len(mine), *mine)
        if v[0]:
            two += struct.pack(">4H", slot[v[1]], slot[v[2]], v[3], 4096 - v[3]) + tail
        else:
            one += struct.pack(">H", slot[v[1]]) + tail
    lists = []
    for number, triangles, how, times in work:
        extra = {}
        if how == "face":                        # a second place, on the sheet that changes
            seen = np.unique(triangles)
            extra = dict(zip(seen.tolist(), range(len(uv_table), len(uv_table) + len(seen))))
            uv_table = np.vstack([uv_table, np.rint(uvs[seen] * times * 4096).astype(int)])
        def corner(v):
            n = metal_at[v] if how == "metal" else int(normal[v])
            return struct.pack(">4H", int(vertex[v]), n, 0, int(uv_at[v])) + (struct.pack(">H", extra[v]) if extra else b"")
        strips, loose = _strips([tuple(t) for t in triangles.tolist()])
        kind = {"face": 2, "metal": 1}.get(how, 0)
        data = b"".join(struct.pack(">BH", 0x98 | kind, len(s)) + b"".join(map(corner, s)) for s in strips)
        if loose:
            data += struct.pack(">BH", 0x90 | kind, len(loose)) + b"".join(map(corner, loose))
        lists.append(["DLST", 0, 0, (number, data + bytes(-len(data) % 32))])
    for d in lists:
        d[1] = len(d[3][1])
    for what, a in (("places", vertices[:, 4:]), ("directions", table), ("picture places", uv_table)):
        if np.abs(a).max() > 32767:
            raise ValueError("%s: %s out of reach" % (model.name, what))
    new = {"INFO": (0, struct.pack(">2I", at[name], triples) + raw[0][3][8:]), "MNAM": (0, _word(name)), "VERT": (0, vertices[:, 4:].astype(">i2").tobytes()),
           "NORM": (0, table.astype(">i2").tobytes()), "UV": (0, uv_table.astype(">i2").tobytes()),
           "SKIN": (len(slots), [["NODE", 0, 0, struct.pack(">I", b)] for b in slots] + [[t, 0, 0, d] for t, d in (("ONE", one), ("TWO", two)) if d]),
           "DLHD": (len(lists), lists)}
    return ["MESH", 0, 0, [[tag, *((new[tag][0], v, new[tag][1]) if tag in new else (a, v, x))] for tag, a, v, x in raw]]


def _face_steps(tree, materials):
    """The disc's steps for eyes and mouth, for the ones that have such sheets."""
    out = []
    for step in every((get(tree[0][3], "TAST") or [0, 0, 0, []])[3], "TANM"):
        first = text(get(every(step[3], "SEQ")[0][3], "NAME")[3])[:1]
        if first not in materials.sheets or get(step[3], "NAME")[1] != 1:
            continue
        rows = []
        for tag, a, v, x in step[3]:
            if tag == "NAME":
                x = _word("eyes" if first == "e" else "mouth")
            elif tag == "SEQ" and materials.sheets[first] == (1, 1):       # four columns: the second look is the next one
                x = [list(c) for c in x]
                key = bytearray(get(x, "KEY")[3])
                for i in range(0, len(key) - 47, 48):
                    key[i + 36:i + 40] = struct.pack(">f", struct.unpack_from(">f", key, i + 36)[0] / 2)
                get(x, "KEY")[3] = bytes(key)
            rows.append([tag, a, v, x])
        out.append(["TANM", step[1], step[2], rows])
    return out


def convert(archive, number, characters):
    """The three files of one character, and its pictures in full size {name: picture}."""
    name, template = "c%03d" % number, "c%d00" % (number // 100)
    with open(os.path.join(characters, template, template + "_root.chm"), "rb") as f:
        tree = read(f.read())
    root, model = tree[0][3], Model(archive, name)
    pictures = Pictures(model)
    materials = Materials(pictures)
    order, at, chunks, bank, hair = _skeleton(model, tree, template)
    direction = 1 << struct.unpack(">I", get(root, "QUAN")[3][4:8])[0]
    raw = get(root, "MSST")[3][0][3]
    faces = [m for m in model.meshes if m["name"].startswith("kao")]
    rest = [m for m in sorted(model.meshes, key=lambda m: m["name"].startswith("fur")) if m not in faces]
    meshes = [_skin(raw, node, order[at[node]]["world"], some, model, at, order, materials, direction)
              for node, some in (("obj", rest), ("kao_" + name, faces)) if some]
    steps = _face_steps(tree, materials)
    new = {"MSET": (len(materials.chunks), materials.chunks), "TAST": (len(steps), steps), "MSST": (len(meshes), meshes),
           "NSET": (len(chunks), chunks), "BANK": (0, struct.pack(">%dH" % len(bank), *bank))}
    tree[0][3] = [[tag, *((new[tag][0], v, new[tag][1]) if tag in new else (a, v, x))] for tag, a, v, x in root
                  if tag != "DGRP" and not (tag == "TAST" and not steps)]
    textures = [["TEX", 0, 0, [["SCEN", 0, 0, [["TSET", 0, 0, pictures.file()]]]]]]
    return {name + "_root.chm": write(tree), name + "_root.tex": write(textures), name + "_root.chd": write(hair)}, pictures.sharp


def _make(job):
    obb, characters, out, sharp, number = job
    with zipfile.ZipFile(obb) as archive:
        files, pictures = convert(archive, number, characters)
    folder = os.path.join(out, "c%03d" % number)
    os.makedirs(folder, exist_ok=True)
    for file, data in files.items():
        path = os.path.join(folder, file)
        with open(path + ".new", "wb") as f:
            f.write(data)
        os.replace(path + ".new", path)
    for file, picture in pictures.items():
        with open(os.path.join(sharp, file + ".dds"), "wb") as f:
            f.write(crop.dds(crop.levels(picture, False)))
    return number


# The window in which one is chosen: (bundle, sprite, x, y, width, height) on the first of two sheets of 1024 x 1024. The second has the
# portraits, eleven in a row of 88 each: the players' own looks, the fifth ones, then MIMICS; and the crescent below them.
SHEET, FACE, ACROSS = 1024, 88, 11
WINDOW = (("world27_0", 0, 0, 856, 411), ("world27_1", 0, 420, 719, 82), ("world28", 750, 420, 252, 126), ("btn_decision", 0, 510, 362, 98),
          ("btn_filter_on", 370, 510, 186, 90), ("btn_filter_off", 560, 510, 186, 90), ("frame_deco01_on", 0, 612, 198, 194),
          ("frame_deco01_off", 200, 612, 198, 194), ("solo5_0", 0, 820, 150, 150), ("solo5_1", 160, 820, 150, 150),
          ("solo5_2", 320, 820, 150, 150), ("solo5_3", 480, 820, 150, 150), ("world22", 640, 820, 108, 90), ("world27_2", 760, 820, 91, 83),
          ("kasoru_0", 860, 820, 96, 96))
CRESCENT = ("world9a_0", 0, 630, 240, 382)
FACES = tuple(range(32)) + tuple(range(112, 120)) + (79, 79, 36, 71, 104, 105, 106, 80, 80, 107, 81, 81, 50, 50, 50, 50, 50, 51, 53, 89, 82, 83,
                                                   83, 84, 84, 62, 85, 87, 86, 45, 46, 108, 109, 110, 111)


def _sized(picture, w, h):
    """In another size, colours weighed by how visible they are."""
    a = picture[..., 3:] / 255
    x = np.dstack([picture[..., :3] * a, picture[..., 3:]])
    while x.shape[0] >= 2 * h and x.shape[1] >= 2 * w:
        x = x[:x.shape[0] // 2 * 2, :x.shape[1] // 2 * 2]
        x = (x[::2, ::2] + x[1::2, ::2] + x[::2, 1::2] + x[1::2, 1::2]) / 4
    x = np.clip(crop.resample(x, 0, 0, x.shape[1], x.shape[0], w, h), 0, 255)
    return np.dstack([x[..., :3] / np.maximum(x[..., 3:] / 255, 1 / 255), x[..., 3:]])


def _window(archive):
    """The pictures of the remaster's own window for it, as the disc's game keeps pictures: RGBA8, in tiles of 4 x 4."""
    common, own = (archive.read("assets/Android/ui/" + n) for n in ("monomaneui_common_tex", "monomaneui"))
    sheets = {t[0]: etc2.decode(t[4], t[1], t[2], True)[::-1].astype(float)
              for b in (common, own) for t in unity.textures(b) if t[3] == 47}
    whole = {}
    for name, (w, h), sheet, (x, y, pw, ph), (ox, oy) in unity.sprites(common):
        picture, part = np.zeros((round(h), round(w), 4)), sheets[sheet]
        left, top = int(x), len(part) - int(y) - round(ph)
        part = part[top:top + round(ph), left:left + round(pw)]
        down, across = round(h) - int(oy) - len(part), int(ox)
        down = max(0, down)
        part = part[:len(picture) - down, :picture.shape[1] - across]
        picture[down:down + len(part), across:across + part.shape[1]] = part
        whole[name] = picture
    out = np.zeros((2, SHEET, SHEET, 4))
    for page, (name, x, y, w, h) in [(0, s) for s in WINDOW] + [(1, CRESCENT)]:
        out[page, y:y + h, x:x + w] = _sized(whole[name], w, h)
    faces = next(sheets[t[0]] for t in unity.textures(own) if t[0] == "face_a")
    for i, face in enumerate(FACES):
        x, y = int(face % 8 * 136.5), int(face // 8 * 136.5)
        at, to = i // ACROSS * FACE, i % ACROSS * FACE
        out[1, at:at + FACE, to:to + FACE] = _sized(faces[y:y + 136, x:x + 136], FACE, FACE)
    q = np.clip(out + 0.5, 0, 255).astype("u1").reshape(2, SHEET // 4, 4, SHEET // 4, 4, 4).transpose(0, 1, 3, 2, 4, 5).reshape(-1, 16, 4)
    return b"MIMICUI1" + np.concatenate([q[:, :, [3, 0]].reshape(-1, 32), q[:, :, [1, 2]].reshape(-1, 32)], 1).tobytes()


def make(obb, disc_folder, user, threads, tell=lambda share: None, only=None):
    """Writes <user>/looks (a disc-shaped folder the game reads beside the disc) and the pictures' sharp versions; returns how many."""
    out = os.path.join(user, FOLDER, "dvd", "char", "pc")
    sharp = os.path.join(user, "texture_replacements", FOLDER)
    os.makedirs(out, exist_ok=True)
    os.makedirs(sharp, exist_ok=True)
    if not only:
        for f in os.listdir(sharp):
            if f.startswith("tex1_") and f.endswith(".dds"):
                os.remove(os.path.join(sharp, f))
    characters = os.path.join(disc_folder, "files", "dvd", "char", "pc")
    with zipfile.ZipFile(obb) as archive:
        inside = set(archive.namelist())
        path = os.path.join(user, FOLDER, "window.bin")
        with open(path + ".new", "wb") as f:
            f.write(_window(archive))
        os.replace(path + ".new", path)
    numbers = [n for n in (only or FIFTH + MIMICS) if "assets/Android/c%03d" % n in inside]
    with ProcessPoolExecutor(threads) as pool:
        for i, _ in enumerate(pool.map(_make, [(obb, characters, out, sharp, n) for n in numbers])):
            tell((i + 1) / len(numbers))
    return len(numbers)
