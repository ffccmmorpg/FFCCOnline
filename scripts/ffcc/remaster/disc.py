"""The textures on the GameCube disc: names, pictures, and the file name the port gives a replacement."""
import os, struct
import numpy as np

# The disc's format byte: (GX texture format, bits per texel). The palette formats, only used by menus, are separate.
FORMATS = {0: (6, 32), 1: (4, 16), 5: (0, 4), 6: (14, 4), 7: (3, 16), 8: (3, 16), 9: (1, 8), 10: (14, 4)}
PALETTES = {2: (9, 8, 256), 3: (8, 4, 16)}       # and the number of colours
CMPR, RGBA8, IA8 = 14, 6, 3


def _chunks(b, p, end):
    while p + 16 <= end:
        size = struct.unpack_from(">I", b, p + 4)[0]
        yield b[p:p + 4], p + 16, size
        p = (p + 16 + size + 15) & ~15


def textures(folder, area):
    """Every texture of map `area` ("stg023/map000"), each a dict."""
    out, n, last = [], 0, False
    while True:
        path = os.path.join(folder, "files", "dvd", "map", *(area + "_%d.mtx" % n).split("/"))
        if last or not os.path.isfile(path):
            if n == 0:
                raise FileNotFoundError(path)
            return out
        with open(path, "rb") as f:
            b = f.read()
        for kind, p, size in _chunks(b, 0, len(b)):
            if kind != b"TSET":
                continue
            last |= struct.unpack_from(">I", b, p - 8)[0] == 1        # the game stops here even when more files follow
            for kind, q, length in _chunks(b, p, p + size):
                if kind != b"TXTR":
                    continue
                part = {k: b[at:at + s] for k, at, s in _chunks(b, q, q + length)}
                out.append(_texture(part, os.path.basename(path)))
        n += 1


def _name(part):
    return part[b"NAME"].split(b"\0")[0].decode("latin1")


def _texture(part, file):
    width, height = struct.unpack(">II", part[b"SIZE"][:8])
    fmt, bits = FORMATS.get(part[b"FMT "][0], (None, 0))
    known = part[b"FMT "][0]
    if known in PALETTES:
        fmt, bits, count = PALETTES[known]
        return dict(name=_name(part), width=width, height=height, format=None, levels=1, file=file, indexed=fmt,
                    raw=part[b"IMAG"][:width * height * bits // 8], palette=part[b"PALT"][:count * 4])
    return dict(name=_name(part), width=width, height=height, format=fmt,
                levels=part[b"FMT "][1], raw=part[b"IMAG"][:width * height * bits // 8], file=file)


def menus(folder):
    """The folders of the menus below dvd: one for each language in the European version, a single one in the others."""
    return [w for w in ("uk/menu", "fr/menu", "gr/menu", "it/menu", "sp/menu", "menu") if os.path.isdir(os.path.join(folder, "files", "dvd", w))]


def loose(folder, where, ending):
    """Every texture in the files below dvd/<where>, whatever they are packed in."""
    out, top = [], os.path.join(folder, "files", "dvd", where)
    if not os.path.isdir(top):
        raise FileNotFoundError(top)
    for at, folders, names in os.walk(top):
        folders.sort()
        for name in sorted(names):
            if not name.lower().endswith(ending):
                continue
            with open(os.path.join(at, name), "rb") as f:
                b = f.read()
            p = b.find(b"TXTR")
            while p >= 0:
                if p % 16 == 0 and p + 16 <= len(b):
                    size = struct.unpack_from(">I", b, p + 4)[0]
                    if size <= len(b) - p - 16:
                        part = {k: b[q:q + s] for k, q, s in _chunks(b, p + 16, p + 16 + size)}
                        if {b"SIZE", b"FMT ", b"NAME", b"IMAG"} <= part.keys():
                            t = _texture(part, name)
                            if t["width"] and t["height"]:
                                out.append(t)
                p = b.find(b"TXTR", p + 4)
    return out


def _tiles(texels, width, height, tw, th):
    return texels.reshape(height // th, width // tw, th, tw, -1).transpose(0, 2, 1, 3, 4).reshape(height, width, -1)


def picture(t):
    """RGBA8 picture, or None for a format that is not needed here."""
    if t["format"] is None:
        return None
    w, h, raw = t["width"], t["height"], np.frombuffer(t["raw"], np.uint8)
    if t["format"] == IA8:
        x = _tiles(raw.reshape(-1, 2), w, h, 4, 4)
        return np.concatenate([x[..., 1:]] * 3 + [x[..., :1]], -1)
    if t["format"] == RGBA8:
        x = raw.reshape(-1, 2, 16, 2)
        return _tiles(np.concatenate([x[:, 0, :, 1:], x[:, 1], x[:, 0, :, :1]], -1), w, h, 4, 4)
    if t["format"] != CMPR or w < 8 or h < 8:
        return None
    x = raw.reshape(-1, 8)
    ends = x[:, :4].copy().view(">u2").astype(int)
    r, g, b = ends >> 11, ends >> 5 & 63, ends & 31
    c = np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, r * 0 + 255], -1)
    c0, c1, four = c[:, 0], c[:, 1], (ends[:, 0] > ends[:, 1])[:, None]
    c2 = np.where(four, (c0 * 5 + c1 * 3) >> 3, (c0 + c1) >> 1)
    c3 = np.where(four, (c0 * 3 + c1 * 5) >> 3, (c0 + c1) >> 1)
    c3[~four[:, 0], 3] = 0
    which = (x[:, 4:, None] >> np.array([6, 4, 2, 0]) & 3).reshape(-1, 16)
    texels = np.stack([c0, c1, c2, c3], 1)[np.arange(len(x))[:, None], which].astype(np.uint8)
    small = texels.reshape(-1, 2, 2, 4, 4, 4).transpose(0, 1, 3, 2, 4, 5).reshape(-1, 64, 4)     # 2x2 blocks to 8x8 tiles
    return _tiles(small, w, h, 8, 8)


def menu_picture(t):
    """RGBA8 picture of a menu texture and the two file names of its replacement. The game draws such a texture twice, with
    another palette each time: green and red are in the first, alpha and blue in the second."""
    w, h, raw = t["width"], t["height"], np.frombuffer(t["raw"], np.uint8)
    if t["indexed"] == 9:
        x = _tiles(raw[:, None], w, h, 8, 4)[..., 0]
    else:
        x = _tiles(np.stack([raw >> 4, raw & 15], -1).reshape(-1, 1), w, h, 8, 8)[..., 0]
    halves = np.frombuffer(t["palette"], np.uint8).reshape(2, -1, 2)
    first, last = int(x.min()), int(x.max()) + 1
    name = "tex1_%dx%d_%016x_" % (w, h, _xxh64(t["raw"]))
    return (np.stack([halves[0, x, 1], halves[0, x, 0], halves[1, x, 1], halves[1, x, 0]], -1),
            [name + "%016x_%d" % (_xxh64(half[first:last].tobytes()), t["indexed"]) for half in halves])


def file_name(t):
    if t["format"] is None:                 # a palette picture: not handled, but it has to be told apart
        return t["name"]
    return "tex1_%dx%d_%016x_%d" % (t["width"], t["height"], _xxh64(t["raw"]), t["format"])


_M = (1 << 64) - 1
_P1, _P2, _P3, _P4, _P5 = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9, 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)


def _rol(x, n):
    return (x << n | x >> 64 - n) & _M


def _round(a, x):
    return _rol((a + x * _P2) & _M, 31) * _P1 & _M


def _xxh64(b):
    p = len(b) & ~31
    if p:
        v = [(_P1 + _P2) & _M, _P2, 0, -_P1 & _M]
        for four in struct.iter_unpack("<4Q", b[:p]):
            v = [_round(a, x) for a, x in zip(v, four)]
        h = sum(_rol(a, n) for a, n in zip(v, (1, 7, 12, 18))) & _M
        for a in v:
            h = ((h ^ _round(0, a)) * _P1 + _P4) & _M
    else:
        h = _P5
    h = (h + len(b)) & _M
    while p + 8 <= len(b):
        h = (_rol(h ^ _round(0, struct.unpack_from("<Q", b, p)[0]), 27) * _P1 + _P4) & _M
        p += 8
    if p + 4 <= len(b):
        h = (_rol(h ^ struct.unpack_from("<I", b, p)[0] * _P1 & _M, 23) * _P2 + _P3) & _M
        p += 4
    for x in b[p:]:
        h = _rol(h ^ x * _P5 & _M, 11) * _P1 & _M
    for shift, mul in ((33, _P2), (29, _P3), (32, 1)):
        h = (h ^ h >> shift) * mul & _M
    return h
