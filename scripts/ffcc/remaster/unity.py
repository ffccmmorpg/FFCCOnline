"""Pictures out of the Unity 2018.4 asset bundles in the Android remaster's .obb (a plain zip file)."""
import lzma, struct

ASTC = {48: 4, 49: 5, 50: 6, 51: 8, 52: 10, 53: 12, 54: 4, 55: 5, 56: 6, 57: 8, 58: 10, 59: 12}      # format: block size
TEXTURE_2D, SPRITE, SPRITE_ATLAS = 28, 213, 687078895


class BadBundle(Exception):
    pass


def _lz4(src, size):
    out, i = bytearray(), 0

    def length(n):
        nonlocal i
        if n == 15:
            while True:
                i += 1
                n += src[i - 1]
                if src[i - 1] != 255:
                    break
        return n
    while i < len(src):
        token = src[i]
        i += 1
        n = length(token >> 4)
        out += src[i:i + n]
        i += n
        if i >= len(src):
            break
        back = src[i] | src[i + 1] << 8
        i += 2
        n = length(token & 15) + 4
        start = len(out) - back
        if start < 0 or not back:
            raise BadBundle("damaged LZ4 data")
        if back >= n:
            out += out[start:start + n]
        else:
            out += (bytes(out[start:]) * (n // back + 1))[:n]
    if len(out) != size:
        raise BadBundle("damaged LZ4 data")
    return bytes(out)


def _unpack(data, size, kind):
    if kind == 0:
        return data
    if kind == 1:
        prop, dictionary = data[0], struct.unpack_from("<I", data, 1)[0]
        how = {"id": lzma.FILTER_LZMA1, "dict_size": dictionary, "lc": prop % 9, "lp": prop // 9 % 5, "pb": prop // 45}
        return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[how]).decompress(data[5:], size)
    if kind in (2, 3):
        return _lz4(data, size)
    raise BadBundle("unknown compression %d" % kind)


def files(bundle):
    """{name: bytes} of the files inside a bundle."""
    if not bundle.startswith(b"UnityFS\0"):
        raise BadBundle("not a Unity bundle")
    p = 12
    for _ in range(2):
        p = bundle.index(b"\0", p) + 1
    _, packed, size, flags = struct.unpack_from(">qIII", bundle, p)
    p += 20
    if flags & 0x80:
        info = bundle[len(bundle) - packed:]
    else:
        info = bundle[p:p + packed]
        p += packed
    info = _unpack(info, size, flags & 63)
    count, q, parts = struct.unpack_from(">i", info, 16)[0], 20, []
    for _ in range(count):
        size, packed, flags = struct.unpack_from(">IIH", info, q)
        q += 10
        parts.append(_unpack(bundle[p:p + packed], size, flags & 63))
        p += packed
    data, out = b"".join(parts), {}
    count = struct.unpack_from(">i", info, q)[0]
    q += 4
    for _ in range(count):
        at, size, _ = struct.unpack_from(">qqI", info, q)
        end = info.index(b"\0", q + 20)
        out[info[q + 20:end].decode()] = data[at:at + size]
        q = end + 1
    return out


def _objects(d):
    """(class, bytes, number) of every object in a serialized file."""
    version, start = struct.unpack_from(">4I", d, 0)[2:]
    if version != 17:
        raise BadBundle("unexpected Unity file version %d" % version)
    p = d.index(b"\0", 20) + 5
    trees, count = d[p], struct.unpack_from("<i", d, p + 1)[0]
    p += 5
    classes = []
    for _ in range(count):
        kind = struct.unpack_from("<i", d, p)[0]
        p += 7 + (16 if kind == 114 or kind < 0 else 0) + 16
        if trees:
            nodes, text = struct.unpack_from("<ii", d, p)
            p += 8 + nodes * 24 + text
        classes.append(kind)
    count = struct.unpack_from("<i", d, p)[0]
    p += 4
    for _ in range(count):
        p = (p + 3) & ~3
        number, at, size, kind = struct.unpack_from("<qIIi", d, p)
        p += 20
        yield classes[kind], d[start + at:start + at + size], number


def textures(bundle):
    """Yields (name, width, height, format, data of the largest level); rows run bottom to top."""
    inside = files(bundle)
    for name, d in inside.items():
        if name.endswith((".resS", ".resource")):
            continue
        for kind, x, _ in _objects(d):
            if kind != TEXTURE_2D:
                continue
            n = struct.unpack_from("<I", x, 0)[0]
            title, p = x[4:4 + n].decode("utf8", "replace"), (4 + n + 3) & ~3
            _, _, width, height, _, fmt, _ = struct.unpack_from("<7i", x, p)
            p += 76
            n = struct.unpack_from("<i", x, p)[0]
            if n:
                data = x[p + 4:p + 4 + n]
            else:
                at, size, n = struct.unpack_from("<IIi", x, p + 4)
                if not n:                   # an empty one, to be drawn on while the game runs
                    continue
                data = inside[x[p + 16:p + 16 + n].decode().split("/")[-1]][at:at + size]
            yield title, width, height, fmt, data


class _Reader:
    def __init__(self, x):
        self.x, self.p = x, 0

    def get(self, form="I"):
        out = struct.unpack_from("<" + form, self.x, self.p)
        self.p += struct.calcsize("<" + form)
        return out[0] if len(out) == 1 else out

    def text(self):
        n = self.get()
        self.p += n
        out = self.x[self.p - n:self.p].decode("utf8", "replace")
        self.p = (self.p + 3) & ~3
        return out


def sprites(bundle):
    """Yields (name, (width, height), sheet, (x, y, width, height), (x, y)) for the pictures that menus are made of: where on
    which texture a sprite is, measured from the bottom, and where that part lies in the whole sprite."""
    sheets, found, places = {}, [], {}
    for file, d in files(bundle).items():
        if file.endswith((".resS", ".resource")):
            continue
        for kind, x, number in _objects(d):
            r = _Reader(x)
            if kind == TEXTURE_2D:
                sheets[number] = r.text()
            elif kind == SPRITE:
                name, area = r.text(), r.get("4f")
                r.get("10f")                            # offset, border, size of a pixel, pivot, and the outset
                r.p = (r.p + 1 + 3) & ~3
                key = r.get("24s")
                for _ in range(r.get()):
                    r.text()
                r.get("iq")
                found.append((name, area, key, r.get("iq")[1]))
            elif kind == SPRITE_ATLAS:
                r.text()
                for _ in range(r.get()):
                    r.get("iq")
                for _ in range(r.get()):
                    r.text()
                for _ in range(r.get()):
                    key, sheet, _, area, offset, _, _, _, settings = (r.get(f) for f in ("24s", "iq", "iq", "4f", "2f", "2f", "4f", "f", "I"))
                    if not settings >> 2 & 15:          # else it is turned
                        places[key] = sheet[1], area, offset
    for name, area, key, own in found:
        sheet, part, offset = places.get(key, (own, area, (0, 0)))
        if sheet in sheets:
            yield name, area[2:], sheets[sheet], part, offset
