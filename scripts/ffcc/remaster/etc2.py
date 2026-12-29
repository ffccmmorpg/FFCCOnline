"""ETC2 pictures, with or without the 8-bit alpha that EAC adds: what the remaster's menu sheets are stored as."""
import numpy as np

FORMATS = {45: False, 47: True}                 # Unity's texture formats, and whether they have alpha
_STEPS = np.array([(2, 8), (5, 17), (9, 29), (13, 42), (18, 60), (24, 80), (33, 106), (47, 183)])
_APART = np.array([3, 6, 11, 16, 23, 32, 41, 64])
_ALPHA = np.array([
    (-3, -6, -9, -15, 2, 5, 8, 14), (-3, -7, -10, -13, 2, 6, 9, 12), (-2, -5, -8, -13, 1, 4, 7, 12), (-2, -4, -6, -13, 1, 3, 5, 12),
    (-3, -6, -8, -12, 2, 5, 7, 11), (-3, -7, -9, -11, 2, 6, 8, 10), (-4, -7, -8, -11, 3, 6, 7, 10), (-3, -5, -8, -11, 2, 4, 7, 10),
    (-2, -6, -8, -10, 1, 5, 7, 9), (-2, -5, -8, -10, 1, 4, 7, 9), (-2, -4, -8, -10, 1, 3, 7, 9), (-2, -5, -7, -10, 1, 4, 6, 9),
    (-3, -4, -7, -10, 2, 3, 6, 9), (-1, -2, -3, -10, 0, 1, 2, 9), (-4, -6, -8, -9, 3, 5, 7, 8), (-3, -5, -7, -9, 2, 4, 6, 8)])


def decode(data, width, height, alpha):
    """RGBA8 picture, rows in the order the file stores them."""
    nx, ny = -(-width // 4), -(-height // 4)
    size = 16 if alpha else 8
    words = np.frombuffer(data, ">u8", nx * ny * size // 8).astype(np.uint64).reshape(nx * ny, -1)
    out = np.full((nx * ny, 16, 4), 255, np.uint8)      # the pixels of a block go down its columns
    # Large parts of a sheet are empty: equal blocks need doing only once.
    if alpha:
        some, which = np.unique(words[:, 0], return_inverse=True)
        out[..., 3] = _alpha(some)[which.reshape(-1)]
    some, which = np.unique(words[:, -1], return_inverse=True)
    out[..., :3] = _colour(some)[which.reshape(-1)]
    return out.reshape(ny, nx, 4, 4, 4).transpose(0, 3, 1, 2, 4).reshape(ny * 4, nx * 4, 4)[:height, :width]


def _field(w, at, n):
    return (w >> np.uint64(at) & np.uint64((1 << n) - 1)).astype(np.int64)


def _alpha(w):
    index = np.stack([_field(w, 45 - 3 * i, 3) for i in range(16)], 1)
    return np.clip(_field(w, 56, 8)[:, None] + _field(w, 52, 4)[:, None] * _ALPHA[_field(w, 48, 4)[:, None], index], 0, 255).astype(np.uint8)


def _wide(v, bits):
    return v << 8 - bits | v >> 2 * bits - 8


def _colour(w):
    f = lambda at, n: _field(w, at, n)
    pick = np.stack([_field(w, 16 + i, 1) << 1 | _field(w, i, 1) for i in range(16)], 1)
    x, y = np.arange(16) >> 2, np.arange(16) & 3
    flip, both = f(32, 1) == 1, f(33, 1) == 1
    # The usual two halves, each a colour that is made lighter or darker.
    first = np.stack([f(59, 5), f(51, 5), f(43, 5)], 1)
    second = first + np.stack([(f(s, 3) ^ 4) - 4 for s in (56, 48, 40)], 1)
    a = np.where(both[:, None], _wide(first, 5), np.stack([f(60, 4), f(52, 4), f(44, 4)], 1) * 17)
    b = np.where(both[:, None], _wide(second & 31, 5), np.stack([f(56, 4), f(48, 4), f(40, 4)], 1) * 17)
    half = np.where(flip[:, None], y > 1, x > 1)
    step = _STEPS[np.where(half, f(34, 3)[:, None], f(37, 3)[:, None]), pick & 1] * np.where(pick & 2, -1, 1)
    out = np.where(half[..., None], b[:, None], a[:, None]) + step[..., None]
    # Sums that do not fit stand for the three other kinds of block.
    over = ((second < 0) | (second > 31)) & both[:, None]
    t = over[:, 0]
    h = over[:, 1] & ~t
    p = over[:, 2] & ~t & ~h
    if t.any():
        f = lambda at, n, w=w[t]: _field(w, at, n)
        one = np.stack([f(59, 2) << 2 | f(56, 2), f(52, 4), f(48, 4)], 1) * 17
        two = np.stack([f(44, 4), f(40, 4), f(36, 4)], 1) * 17
        d = _APART[f(34, 2) << 1 | f(32, 1)][:, None]
        out[t] = np.stack([one, two + d, two, two - d], 1)[np.arange(len(one))[:, None], pick[t]]
    if h.any():
        f = lambda at, n, w=w[h]: _field(w, at, n)
        one = np.stack([f(59, 4), f(56, 3) << 1 | f(52, 1), f(51, 1) << 3 | f(47, 3)], 1)
        two = np.stack([f(43, 4), f(39, 4), f(35, 4)], 1)
        order = (one @ [256, 16, 1] >= two @ [256, 16, 1]).astype(int)
        d = _APART[f(34, 1) << 2 | f(32, 1) << 1 | order][:, None]
        one, two = one * 17, two * 17
        out[h] = np.stack([one + d, one - d, two + d, two - d], 1)[np.arange(len(one))[:, None], pick[h]]
    if p.any():
        f = lambda at, n, w=w[p]: _field(w, at, n)
        start = np.stack([_wide(f(57, 6), 6), _wide(f(56, 1) << 6 | f(49, 6), 7), _wide(f(48, 1) << 5 | f(43, 2) << 3 | f(39, 3), 6)], 1)[:, None]
        right = np.stack([_wide(f(34, 5) << 1 | f(32, 1), 6), _wide(f(25, 7), 7), _wide(f(19, 6), 6)], 1)[:, None]
        down = np.stack([_wide(f(13, 6), 6), _wide(f(6, 7), 7), _wide(f(0, 6), 6)], 1)[:, None]
        out[p] = x[None, :, None] * (right - start) + y[None, :, None] * (down - start) + 4 * start + 2 >> 2
    return np.clip(out, 0, 255).astype(np.uint8)
