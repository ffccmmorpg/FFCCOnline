"""Pictures out of the Unity 2018.4 asset bundles in the Android remaster's .obb (a plain zip file)."""
import lzma, struct

ASTC = {48: 4, 49: 5, 50: 6, 51: 8, 52: 10, 53: 12, 54: 4, 55: 5, 56: 6, 57: 8, 58: 10, 59: 12}      # format: block size
TEXTURE_2D = 28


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
    """(class, bytes) of every object in a serialized file."""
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
        _, at, size, kind = struct.unpack_from("<qIIi", d, p)
        p += 20
        yield classes[kind], d[start + at:start + at + size]


def textures(bundle):
    """Yields (name, width, height, format, data of the largest level); rows run bottom to top."""
    inside = files(bundle)
    for name, d in inside.items():
        if name.endswith((".resS", ".resource")):
            continue
        for kind, x in _objects(d):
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
                data = inside[x[p + 16:p + 16 + n].decode().split("/")[-1]][at:at + size]
            yield title, width, height, fmt, data
