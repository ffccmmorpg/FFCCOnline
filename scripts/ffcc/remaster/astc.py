"""ASTC (LDR, 2D) to RGBA8 with numpy only. Blocks that share a layout are decoded together."""
import numpy as np

# Largest value + 1, (trits, quints, bits), smallest range first.
_RANGES = [(2, 0, 0, 1), (3, 1, 0, 0), (4, 0, 0, 2), (5, 0, 1, 0), (6, 1, 0, 1), (8, 0, 0, 3), (10, 0, 1, 1),
           (12, 1, 0, 2), (16, 0, 0, 4), (20, 0, 1, 2), (24, 1, 0, 3), (32, 0, 0, 5), (40, 0, 1, 3), (48, 1, 0, 4),
           (64, 0, 0, 6), (80, 0, 1, 4), (96, 1, 0, 5), (128, 0, 0, 7), (160, 0, 1, 5), (192, 1, 0, 6), (256, 0, 0, 8)]
_COLOUR_RANGES = [r for r in _RANGES if r[0] >= 6]


def _ise_bits(n, trits, quints, bits):
    return n * bits + (trits and (8 * n + 4) // 5) + (quints and (7 * n + 2) // 3)


def _number(bits, at, count):
    """Little-endian number from `count` bits at `at` (bits: blocks x bit, zero past the end)."""
    out = np.zeros(len(bits), np.int64)
    for i in range(count):
        if at + i < bits.shape[1]:
            out |= bits[:, at + i].astype(np.int64) << i
    return out


def _ise(bits, n, trits, quints, width):
    """Integer sequence: (trit or quint digit, plain bits), each blocks x n."""
    digit, low = np.zeros((len(bits), n), np.int64), np.zeros((len(bits), n), np.int64)
    at = 0
    if trits:
        layout = ((0, 2), (2, 2), (4, 1), (5, 2), (7, 1))
    elif quints:
        layout = ((0, 3), (3, 2), (5, 2))
    else:
        for i in range(n):
            low[:, i] = _number(bits, i * width, width)
        return digit, low
    for first in range(0, n, len(layout)):
        packed = np.zeros(len(bits), np.int64)
        for i, (shift, size) in enumerate(layout):
            if first + i < n:
                low[:, first + i] = _number(bits, at, width)
            at += width
            if first + i < n or True:
                packed |= _number(bits, at, size) << shift
            at += size
        digits = _trits(packed) if trits else _quints(packed)
        for i, d in enumerate(digits):
            if first + i < n:
                digit[:, first + i] = d
    return digit, low


def _trits(t):
    high = (t >> 2 & 7) == 7
    c = np.where(high, (t >> 5 & 7) << 2 | t & 3, t & 31)
    top = (t >> 5 & 3) == 3
    t4 = np.where(high, 2, np.where(top, 2, t >> 7 & 1))
    t3 = np.where(high, 2, np.where(top, t >> 7 & 1, t >> 5 & 3))
    a, b = (c & 3) == 3, (c >> 2 & 3) == 3
    t2 = np.where(a | b, 2, c >> 4 & 1)
    t1 = np.where(a, c >> 4 & 1, np.where(b, 2, c >> 2 & 3))
    c0, c1, c2, c3 = c & 1, c >> 1 & 1, c >> 2 & 1, c >> 3 & 1
    t0 = np.where(a, c3 << 1 | c2 & (1 - c3), np.where(b, c & 3, c1 << 1 | c0 & (1 - c1)))
    return t0, t1, t2, t3, t4


def _quints(q):
    q0 = q & 1
    three = (q >> 1 & 3) == 3
    both = three & ((q >> 5 & 3) == 0)
    c = np.where(three, (q >> 3 & 3) << 3 | (~(q >> 5) & 3) << 1 | q0, q & 31)
    five = (c & 7) == 5
    d2 = np.where(both, q0 << 2 | ((q >> 4 & 1) & (1 - q0)) << 1 | (q >> 3 & 1) & (1 - q0), np.where(three, 4, q >> 5 & 3))
    d1 = np.where(both | five, 4, c >> 3 & 3)
    d0 = np.where(both, 4, np.where(five, c >> 3 & 3, c & 7))
    return d0, d1, d2


def _replicate(low, width, to):
    out = np.zeros_like(low)
    shift = to - width
    while shift > -width:
        out |= low << shift if shift >= 0 else low >> -shift
        shift -= width
    return out


# Bit patterns of the B constant, most significant first ('0' or the letter of a value bit).
_COLOUR = {(1, 1): (204, "000000000"), (1, 2): (93, "b000b0bb0"), (1, 3): (44, "cb000cbcb"), (1, 4): (22, "dcb000dcb"),
           (1, 5): (11, "edcb000ed"), (1, 6): (5, "fedcb000f"), (0, 1): (113, "000000000"), (0, 2): (54, "b0000bb00"),
           (0, 3): (26, "cb0000cbc"), (0, 4): (13, "dcb0000dc"), (0, 5): (6, "edcb0000e")}
_WEIGHT = {(1, 1): (50, "0000000"), (1, 2): (23, "b000b0b"), (1, 3): (11, "cb000cb"), (0, 1): (28, "0000000"), (0, 2): (13, "b0000b0")}


def _scatter(low, pattern):
    out = np.zeros_like(low)
    for ch in pattern:
        out = out << 1 | (0 if ch == "0" else low >> (ord(ch) - 97) & 1)
    return out


def _colours(bits, n, trits, quints, width):
    digit, low = _ise(bits, n, trits, quints, width)
    if not trits and not quints:
        return _replicate(low, width, 8)
    c, pattern = _COLOUR[trits, width]
    a = (low & 1) * 511
    t = (digit * c + _scatter(low, pattern)) ^ a
    return a & 128 | t >> 2


def _weights(bits, n, trits, quints, width):
    digit, low = _ise(bits, n, trits, quints, width)
    if not trits and not quints:
        w = _replicate(low, width, 6)
    elif width == 0:
        w = np.array([0, 32, 63, 0, 0] if trits else [0, 16, 32, 47, 63])[digit]
    else:
        c, pattern = _WEIGHT[trits, width]
        a = (low & 1) * 127
        t = (digit * c + _scatter(low, pattern)) ^ a
        w = a & 32 | t >> 2
    return w + (w > 32)


def _mode(mode):
    """(grid width, grid height, two planes, weight range) or None when the block is not decodable."""
    a, b = mode >> 5 & 3, mode >> 7 & 3
    planes, high = mode >> 10 & 1, mode >> 9 & 1
    if mode & 3:
        r = mode >> 4 & 1 | (mode & 3) << 1
        w, h = {0: (b + 4, a + 2), 1: (b + 8, a + 2), 2: (a + 2, b + 8),
                3: ((b & 1) + 2, a + 2) if b & 2 else (a + 2, (b & 1) + 6)}[mode >> 2 & 3]
    else:
        r = mode >> 4 & 1 | (mode >> 2 & 3) << 1
        if b == 0:
            w, h = 12, a + 2
        elif b == 1:
            w, h = a + 2, 12
        elif b == 2:
            w, h, planes, high = a + 6, (mode >> 9 & 3) + 6, 0, 0
        elif a < 2:
            w, h = ((6, 10), (10, 6))[a]
        else:
            return None
    if r < 2:
        return None
    return w, h, planes, _RANGES[r - 2 + 6 * high]


def _endpoints(cem, v):
    """The two RGBA ends of the LDR colour modes; v: blocks x values."""
    v = [v[:, i] for i in range(v.shape[1])]
    full = np.full_like(v[0], 255)

    def contract(r, g, b, a):
        return (r + b) >> 1, (g + b) >> 1, b, a

    def transfer(a, b):          # moves the top bit of a into b, a becomes a signed offset
        b = b >> 1 | a & 128
        a = a >> 1 & 63
        return np.where(a & 32, a - 64, a), b

    if cem == 0:
        lo, hi = (v[0],) * 3 + (full,), (v[1],) * 3 + (full,)
    elif cem == 1:
        l0 = v[0] >> 2 | v[1] & 0xC0
        l1 = np.minimum(l0 + (v[1] & 63), 255)
        lo, hi = (l0,) * 3 + (full,), (l1,) * 3 + (full,)
    elif cem == 4:
        lo, hi = (v[0],) * 3 + (v[2],), (v[1],) * 3 + (v[3],)
    elif cem == 5:
        d, b = transfer(v[1], v[0])
        e, c = transfer(v[3], v[2])
        lo, hi = (b,) * 3 + (c,), (b + d,) * 3 + (c + e,)
    elif cem in (6, 10):
        a0, a1 = (v[4], v[5]) if cem == 10 else (full, full)
        lo, hi = tuple(x * v[3] >> 8 for x in v[:3]) + (a0,), (v[0], v[1], v[2], a1)
    elif cem in (8, 12):
        a0, a1 = (v[6], v[7]) if cem == 12 else (full, full)
        swap = v[1] + v[3] + v[5] < v[0] + v[2] + v[4]
        lo = tuple(np.where(swap, x, y) for x, y in zip(contract(v[1], v[3], v[5], a1), (v[0], v[2], v[4], a0)))
        hi = tuple(np.where(swap, x, y) for x, y in zip(contract(v[0], v[2], v[4], a0), (v[1], v[3], v[5], a1)))
    elif cem in (9, 13):
        (dr, r), (dg, g), (db, b) = transfer(v[1], v[0]), transfer(v[3], v[2]), transfer(v[5], v[4])
        da, a = transfer(v[7], v[6]) if cem == 13 else (full * 0, full)
        swap = dr + dg + db < 0
        far = (r + dr, g + dg, b + db, a + da)
        lo = tuple(np.where(swap, x, y) for x, y in zip(contract(*far), (r, g, b, a)))
        hi = tuple(np.where(swap, x, y) for x, y in zip(contract(r, g, b, a), far))
    else:
        raise ValueError("HDR block in an LDR texture")
    return np.clip(np.stack(lo, -1), 0, 255), np.clip(np.stack(hi, -1), 0, 255)


def _partitions(seed, count, bw, bh):
    """Which partition each texel belongs to: blocks x texels."""
    seed = seed.astype(np.uint32) + np.uint32((count - 1) * 1024)
    r = seed.copy()
    for op, n in (("x>", 15), ("-<", 17), ("+<", 7), ("+<", 4), ("x>", 5), ("+<", 16), ("x>", 7), ("x>", 3), ("x<", 6), ("x>", 17)):
        s = r << np.uint32(n) if op[1] == "<" else r >> np.uint32(n)
        r = r ^ s if op[0] == "x" else r + s if op[0] == "+" else r - s
    y, x = np.mgrid[0:bh, 0:bw].reshape(2, 1, -1).astype(np.int64)
    if bw * bh < 31:
        x, y = x * 2, y * 2
    s = [((r >> np.uint32(k)).astype(np.int64) & 15) ** 2 for k in (0, 4, 8, 12, 16, 20, 24, 28)]
    r, seed = r.astype(np.int64), seed.astype(np.int64)
    p, q = np.where(seed & 2, 4, 5), np.full(len(seed), 6 if count == 3 else 5)
    s1, s2 = np.where(seed & 1, p, q), np.where(seed & 1, q, p)
    s = [v >> (s2 if i & 1 else s1) for i, v in enumerate(s)]
    score = [(s[2 * i][:, None] * x + s[2 * i + 1][:, None] * y + (r >> k)[:, None]) & 63 if i < count else np.full((len(r), bw * bh), -1)
             for i, k in enumerate((14, 10, 6, 2))]
    return np.argmax(np.stack(score, -1), -1)


def decode(data, width, height, bw, bh):
    """RGBA8 picture, rows in the order the file stores them."""
    return decode_all([(data, width, height)], bw, bh)[0]


def decode_all(pictures, bw, bh):
    """Several (data, width, height) at once: faster than one by one, as equal kinds of blocks are handled together."""
    sizes = [(-(-w // bw), -(-h // bh), w, h) for _, w, h in pictures]
    blocks = _blocks(np.concatenate([np.frombuffer(p[0], np.uint8, nx * ny * 16) for p, (nx, ny, _, _) in zip(pictures, sizes)]), bw, bh)
    out, at = [], 0
    for nx, ny, width, height in sizes:
        own = blocks[at:at + nx * ny]
        out.append(own.reshape(ny, nx, bh, bw, 4).transpose(0, 2, 1, 3, 4).reshape(ny * bh, nx * bw, 4)[:height, :width])
        at += nx * ny
    return out


def _blocks(raw, bw, bh):
    raw = raw.reshape(-1, 16)
    bits = np.unpackbits(raw, axis=1, bitorder="little")
    mode = _number(bits, 0, 11)
    parts = _number(bits, 11, 2) + 1
    out = np.zeros((len(raw), bh * bw, 4), np.uint8)
    out[:] = 255, 0, 255, 255                      # the format's own colour for broken blocks
    void = (mode & 511) == 508
    out[void] = raw[void][:, None, 9::2]
    cem = np.where(parts == 1, _number(bits, 13, 4), _number(bits, 23, 6))
    kind = np.where(void, -1, mode | parts << 11 | cem << 14)
    order = np.argsort(kind, kind="stable")
    starts = np.flatnonzero(np.r_[True, np.diff(kind[order]) != 0])
    for group in np.split(order, starts[1:]):
        if kind[group[0]] >= 0:
            _group(bits[group], int(mode[group[0]]), int(parts[group[0]]), int(cem[group[0]]), bw, bh, out, group)
    return out


def _group(bits, mode, parts, cem, bw, bh, out, group):
    layout = _mode(mode)
    if layout is None:
        return
    gw, gh, planes, (_, trits, quints, width) = layout
    count = gw * gh * (planes + 1)
    size = _ise_bits(count, trits, quints, width)
    if gw > bw or gh > bh or count > 64 or not 24 <= size <= 96 or (planes and parts == 4):
        return
    below = 128 - size
    if parts == 1:
        modes, first = np.full((len(bits), 1), cem), 17
    else:
        first = 29
        if cem & 3 == 0:
            modes = np.full((len(bits), parts), cem >> 2)
        else:
            extra = 3 * parts - 4
            below -= extra
            field = cem | _number(bits, below, extra) << 6
            modes = np.stack([((cem & 3) - 1 + (field >> (2 + i) & 1)) << 2 | field >> (2 + parts + 2 * i) & 3 for i in range(parts)], -1)
    below -= 2 * planes
    grid = _weights(bits[:, ::-1][:, :size], count, trits, quints, width)
    second = _number(bits, below, 2) if planes else None
    # Blocks whose partitions use other colour modes need their own pass.
    for combo in np.unique(modes, axis=0):
        pick = np.flatnonzero((modes == combo).all(1))
        values = [2 * (int(m) >> 2) + 2 for m in combo]
        fits = [r for r in _COLOUR_RANGES if _ise_bits(sum(values), *r[1:]) <= below - first]
        if sum(values) > 18 or not fits:
            continue
        used = _ise_bits(sum(values), *fits[-1][1:])
        v = _colours(bits[pick, first:first + used], sum(values), *fits[-1][1:])
        ends, at = [], 0
        for m, n in zip(combo, values):
            ends.append(_endpoints(int(m), v[:, at:at + n]))
            at += n
        lo, hi = np.stack([e[0] for e in ends], 1), np.stack([e[1] for e in ends], 1)
        w = grid[pick].reshape(len(pick), gh, gw, planes + 1)
        w = np.pad(w, ((0, 0), (0, 1), (0, 1), (0, 0)), "edge")
        ds, dt = (1024 + bw // 2) // (bw - 1), (1024 + bh // 2) // (bh - 1)
        gs, gt = (ds * np.arange(bw) * (gw - 1) + 32) >> 6, (dt * np.arange(bh) * (gh - 1) + 32) >> 6
        js, fs, jt, ft = gs >> 4, gs & 15, (gt >> 4)[:, None], (gt & 15)[:, None]
        w11 = (fs * ft + 8) >> 4
        w10, w01 = ft - w11, fs - w11
        w00 = 16 - fs - ft + w11
        full = (w[:, jt, js] * w00[None, ..., None] + w[:, jt, js + 1] * w01[None, ..., None]
                + w[:, jt + 1, js] * w10[None, ..., None] + w[:, jt + 1, js + 1] * w11[None, ..., None] + 8) >> 4
        full = full.reshape(len(pick), bw * bh, planes + 1)
        weight = np.repeat(full[..., :1], 4, -1)
        if planes:
            weight = np.where(np.arange(4) == second[pick][:, None, None], full[..., 1:], weight)
        if parts > 1:
            which = _partitions(_number(bits[pick], 13, 10), parts, bw, bh)
            row = np.arange(len(pick))[:, None]
            lo, hi = lo[row, which], hi[row, which]
        out[group[pick]] = (lo * 257 * (64 - weight) + hi * 257 * weight + 32) >> 6 >> 8
