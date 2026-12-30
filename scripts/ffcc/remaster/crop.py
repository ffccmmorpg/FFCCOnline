"""Cuts one replacement picture out of a remaster sheet and writes it as a .dds file with all its smaller levels."""
import struct
import numpy as np


def resample(picture, x, y, w, h, nx, ny, wrap=False):
    """The area at x, y (size w * h) as nx * ny pixels (Catmull-Rom); never looks outside the area."""
    if (nx, ny) == (w, h) and x % 1 == y % 1 == 0:
        return picture[int(y):int(y + h), int(x):int(x + w)].astype(np.float64)
    out = picture.astype(np.float64)
    for axis, at, size, n in ((0, y, h, ny), (1, x, w, nx)):
        first, last = int(np.ceil(at - .01)), int(np.floor(at + size + .01)) - 1
        pos = at + (np.arange(n) + .5) * size / n - .5
        base = np.floor(pos).astype(int)
        t = pos - base
        weights = ((-t + 2 * t ** 2 - t ** 3) / 2, (2 - 5 * t ** 2 + 3 * t ** 3) / 2,
                   (t + 4 * t ** 2 - 3 * t ** 3) / 2, (t ** 3 - t ** 2) / 2)
        total = 0
        for i, weight in enumerate(weights):
            index = base + i - 1
            index = first + (index - first) % (last - first + 1) if wrap else np.clip(index, first, last)
            total = total + out.take(index, axis) * weight.reshape((-1, 1, 1) if axis == 0 else (1, -1, 1))
        out = total
    return out


def _power(size, least):
    n = least
    while n < size - 2:
        n *= 2
    return n


def _join(new, old, repainted):
    """Makes the edges fit their neighbours again. The remaster's tiles were laid out for other scenery and do not always
    meet the next tile, or themselves when repeated, as well as the originals do; fade the difference out inwards."""
    for axis in (0, 1):
        new, old = np.moveaxis(new, axis, 0), np.moveaxis(old, axis, 0)
        n, m = new.shape[0], new.shape[1]
        scale = m // old.shape[1]
        soft = np.ones(4 * scale + 1) / (4 * scale + 1)

        def smooth(row):                    # what is left of an edge without its fine detail
            row = np.pad(row, ((len(soft) // 2,) * 2, (0, 0)), "edge")
            return np.stack([np.convolve(row[:, c], soft, "valid") for c in range(3)], -1)
        thick, across = max(n // old.shape[0], 1), np.abs(np.diff(old, axis=0)).mean() + 1
        fade = np.clip(1 - np.arange(n) / (n / 5), 0, 1)[:, None, None]
        for flip in () if repainted else (1, -1):
            a, b = new[::flip], old[::flip]
            a += smooth(b[:1].mean(0).repeat(scale, 0) - a[:thick].mean(0)) * fade
        if np.abs(old[0] - old[-1]).mean() < 1.5 * across:
            step = (new[-1] - new[0]) / 2
            fade = np.clip(1 - np.arange(n) / (n / 12), 0, 1)[:, None, None]
            new += step * fade - step * fade[::-1]
        new, old = np.moveaxis(new, 0, axis), np.moveaxis(old, 0, axis)
    return new


def _alike(a, b):
    a, b = a - a.mean(), b - b.mean()
    return float((a * b).sum() / max(np.sqrt((a * a).sum() * (b * b).sum()), 1e-3))


def fit(original, sheet, x, y, w, h):
    """The exact bounds, in fractions of a pixel, of what the original shows. Most cells have a border of a few pixels, there
    to keep the next cell out, and not the same on every side: a tile taken with it would sit off its place in the game."""
    height, width = original.shape[:2]
    if min(width, height) < 16:
        return x, y, w, h
    solid = original[..., 3].min() > 127                    # as in match.find
    channels = slice(0, 3) if solid else slice(3, 7)
    old = original.astype(np.float64)
    old = old[..., :3] if solid else np.concatenate([old[..., :3] * old[..., 3:] / 255, old[..., 3:]], -1)

    def like(at, target):
        return _alike(sheet.shrink(*at, target.shape[1], target.shape[0], channels)[0], target)

    def inside(at):
        left, top = min(max(at[0], 0, x - .08 * w), sheet.width), min(max(at[1], 0, y - .08 * h), sheet.height)
        return left, top, min(at[0] + at[2], sheet.width, x + 1.08 * w) - left, min(at[1] + at[3], sheet.height, y + 1.08 * h) - top
    ends = []
    for border in (0, .02, .04):
        at = x + border * w, y + border * h, w * (1 - 2 * border), h * (1 - 2 * border)
        for part in (4, 2, 1):                              # the coarse shapes first, then the detail
            nx, ny = width // part, height // part
            if min(nx, ny) < 16:
                continue
            target = old.reshape(ny, part, nx, part, -1).mean((1, 3))
            u, v = ((np.arange(n) + .5) / n * 2 - 1 for n in (nx, ny))
            u, v = u[None, :, None], v[:, None, None]
            best = like(at, target), at
            for _ in range(12):
                now = sheet.shrink(*at, nx, ny, channels)[0]
                gy, gx = np.gradient(now, axis=(0, 1))
                slopes = np.stack([gx, gy, gx * u, gy * v, now, np.ones_like(now)], -1).reshape(-1, 6)
                step = np.linalg.lstsq(slopes, target.ravel(), rcond=None)[0]
                a, b, c, d = np.clip(step[:4] / max(step[4], .3), -1, 1)      # in pixels of the target; c and d at its edges
                at = inside((at[0] + (a - c) * at[2] / nx, at[1] + (b - d) * at[3] / ny, at[2] * (1 + 2 * c / nx), at[3] * (1 + 2 * d / ny)))
                if not (.84 < at[2] / w < 1.16 and .84 < at[3] / h < 1.16):
                    break
                best = max(best, (like(at, target), at))
                if max(abs(a), abs(b), abs(c), abs(d)) < .01:
                    break
            at = best[1]
        ends.append((like(at, old), at))
    best = max(ends)
    # Too plain a picture gives no hold: then it stays where the grid has it.
    if best[0] < like((x, y, w, h), old) + .003:
        return x, y, w, h
    return tuple(round(float(n), 3) for n in best[1])


def _clean(new, old):
    """Many cells of the sheets, the repainted ones above all, have a few rows of what lies next to them at a side, which
    shows as a line where two pieces of scenery meet. Finds them by the original, which has no such step there, and
    repeats the first good row over them, so that the picture itself stays in its place."""
    new = new.copy()
    for axis in (0, 1):
        for flip in (1, -1):
            a, b = np.moveaxis(new, axis, 0)[::flip], np.moveaxis(old, axis, 0)[::flip]
            most, scale = max(4, len(a) // 40), len(a) // len(b)
            if len(a) < 32 or (a[:most, :, 3] > 127).mean() < .9 or (b[:max(most // scale, 1), :, 3] > 127).mean() < .9:
                continue
            rows = a[..., :3].mean(1) - b[..., :3].mean(1).repeat(scale, 0)       # what is not in the original, row by row
            inner = rows[most:3 * most]
            off = np.abs(rows[:most + 1] - inner.mean(0)).max(1)
            bad = np.flatnonzero(off > max(8, 2.5 * np.abs(inner - inner.mean(0)).max()))
            if len(bad) and bad[-1] < most:                 # further in, it is part of the picture
                n = min(bad[-1] + 2, most) if bad[-1] else 1
                a[:n] = a[n]
    return new


def cut(original, soft, sheet, x, y, w, h, paint=None, alone=False, redrawn=False):
    """The replacement for `original` (RGBA8), with the original's kind of transparency and its overall colours. With
    `paint`, a sheet laid out like `sheet` but in other colours, the picture is taken from there as it is. `alone`: it has no
    neighbours that it must meet at its edges. `redrawn`: it has its own outline, not the original's."""
    height, width = original.shape[:2]
    nx, ny = _power(w, width), _power(h, height)
    old = original.astype(np.float64)
    source = paint or sheet
    sx, sy = x, y
    if paint and original[..., 3].min() < 255:
        # The two sheets may be a few pixels out of step, which shows at a cut-out's edge: go by its outline.
        def off(dx, dy):
            if not (0 <= x + dx <= paint.width - w and 0 <= y + dy <= paint.height - h):
                return 1e9
            outline = paint.shrink(x + dx, y + dy, w, h, width, height, slice(3, 4))[0]
            return np.abs(outline - old[..., 3:]).mean() + .2 * (abs(dx) + abs(dy))
        dx, dy = min(((i, j) for i in range(-4, 5) for j in range(-4, 5)), key=lambda d: off(*d))
        sx, sy = x + dx, y + dy
    new = resample(source.pixels, sx, sy, w, h, nx, ny)
    if original[..., 3].min() == 255:
        new[..., 3] = 255                   # some sheets carry a mask there that the original scenery has no use for
    elif (soft or alone) and not redrawn:
        small = source.shrink(sx, sy, w, h, width, height, slice(6, 7))[0]
        if _alike(small, old[..., 3:]) < 0.9:
            new[..., 3:] = resample(old[..., 3:], 0, 0, width, height, nx, ny, wrap=True)
    new = np.clip(new, 0, 255)
    if not alone:
        new = _clean(new, old)
        # A strip of grass begins where the ground ends, with a row or column that is solid from end to end. Many of the sheets
        # have it half see-through: a gap in the scenery.
        full, starts = old[..., 3] > 250, np.zeros((height, width), bool)
        for turn in (lambda q: q, lambda q: q.T):
            share, at = turn(full).mean(1), turn(starts)
            beside = np.minimum(np.append(share[1:], 0), np.append(0, share[:-1]))
            at[(share > .96) & (beside < .1)] = True
        full &= starts
        new[..., 3][full.repeat(ny // height, 0).repeat(nx // width, 1)] = 255
    seen, was = new[new[..., 3] > 127][:, :3], old[old[..., 3] > 127][:, :3]
    if not paint and len(seen) and len(was):
        # The remaster repainted some tiles lighter or darker to go with its new lighting, which the port does not have.
        small = sheet.shrink(x, y, w, h, width, height, slice(0, 3))[0][old[..., 3] > 127]
        gain = np.clip(was.std(0) / np.maximum(small.std(0), 1), 0.7, 1.4)
        new[..., :3] = np.clip((new[..., :3] - seen.mean(0)) * gain + was.mean(0), 0, 255)
    elif paint and len(was):
        # The same for a repainted tile: undo what the remaster did to the plain one.
        small = sheet.shrink(x, y, w, h, width, height, slice(0, 3))[0][old[..., 3] > 127]
        new[..., :3] = np.clip(new[..., :3] * np.clip(was.mean() / max(small.mean(), 1), 0.6, 1.6), 0, 255)
    if original[..., 3].min() == 255 and not alone:
        new[..., :3] = np.clip(_join(new[..., :3].copy(), old[..., :3], paint is not None), 0, 255)
    return new


def _coarse(x):
    """RGB averages of 4x4 blocks, and which of them are not see-through."""
    h, w = x.shape[0] // 4 * 4, x.shape[1] // 4 * 4
    x = x[:h, :w].astype(np.float64).reshape(h // 4, 4, w // 4, 4, 4)
    weight = (x[..., 3:] > 127).astype(np.float64)
    count = weight.sum((1, 3))
    return (x[..., :3] * weight).sum((1, 3)) / np.maximum(count, 1), count[..., 0] > 7


def lesson(old, new):
    """What `old` was repainted to in `new`: pairs of colours for `tint`."""
    step = new.shape[0] // old.shape[0], new.shape[1] // old.shape[1]
    if min(step) < 1 or min(old.shape[:2]) < 4:
        return np.zeros((0, 6))
    h, w = old.shape[:2]
    new = new[:h * step[0], :w * step[1]].astype(np.float64).reshape(h, step[0], w, step[1], 4).mean((1, 3))
    (a, seen), (b, _) = _coarse(old), _coarse(new)
    return np.concatenate([a[seen], b[seen]], 1)


def tint(old, pairs):
    """`old` in the colours that others like it were repainted to, for a texture that the remaster does not have."""
    pairs = pairs[::max(1, len(pairs) // 6000)]
    coarse, seen = _coarse(old)
    if not seen.any():
        return old.copy()
    coarse[~seen] = coarse[seen].mean(0)
    flat = coarse.reshape(-1, 3)
    near = ((flat[:, None] - pairs[None, :, :3]) ** 2).sum(2)
    k = min(40, len(pairs) - 1)
    best = np.argpartition(near, k, 1)[:, :k]
    after = pairs[best, 3:].mean(1).reshape(coarse.shape)
    height, width = old.shape[:2]
    spread = lambda x: resample(x, 0, 0, x.shape[1], x.shape[0], width, height)
    light = old[..., :3].astype(np.float64).mean(2, keepdims=True) / np.maximum(spread(coarse).mean(2, keepdims=True), 8)
    out = old.astype(np.float64)
    out[..., :3] = np.clip(spread(after) * np.clip(light, 0.4, 1.8), 0, 255)
    return out


def _half(x):
    for axis in (0, 1):
        if x.shape[axis] > 1:
            x = (x.take(range(0, x.shape[axis], 2), axis) + x.take(range(1, x.shape[axis], 2), axis)) / 2
    return x


def levels(picture, soft):
    """The picture and its smaller levels as RGBA8. Colours are averaged by how visible they are, so that see-through
    parts leave no dark rims, and cut-out leaves keep covering as much as they do at full size."""
    a = picture[..., 3:] / 255
    steps = [np.concatenate([picture[..., :3] * a, a], -1)]
    while max(steps[-1].shape[:2]) > 1:
        steps.append(_half(steps[-1]))
    out, under = [], None
    for step in reversed(steps):
        a = step[..., 3:]
        colour = step[..., :3] / np.maximum(a, 1e-6)
        if under is not None:               # nothing visible here: take the colour from the smaller level
            big = under.repeat(step.shape[0] // under.shape[0], 0).repeat(step.shape[1] // under.shape[1], 1)
            colour = np.where(a < .02, big, colour)
        under = colour
        out.append([colour, a])
    out.reverse()
    cover = (out[0][1] > .5).mean()
    if not soft and cover < 1:
        for level in out[1:]:
            edge = np.quantile(level[1], 1 - cover)
            if edge <= .5:
                level[1] = level[1] * (.5 / max(edge, .1))
            else:                           # covers too much: thinner at the rims, but what is solid stays solid
                edge = min(edge, .9)
                level[1] = np.where(level[1] < edge, level[1] * (.5 / edge), 1 - (1 - level[1]) * (.5 / (1 - edge)))
    return [np.clip(np.concatenate([c, a * 255], -1) + .5, 0, 255).astype(np.uint8) for c, a in out]


def dds(steps):
    height, width = steps[0].shape[:2]
    header = struct.pack("<7I44x", 124, 0x2100F, height, width, width * 4, 0, len(steps))
    header += struct.pack("<8I", 32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000)
    header += struct.pack("<5I", 0x401008, 0, 0, 0, 0)
    return b"DDS " + header + b"".join(s.tobytes() for s in steps)
