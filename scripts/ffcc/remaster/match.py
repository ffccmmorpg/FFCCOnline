"""Finds where a disc texture sits on the remaster's sheets.

The remaster put sharper copies of the original tiles on large sheets, one regular grid of cells per size. Every
cell of every plausible size is shrunk to a small thumbnail and compared with the thumbnail of the original; the
best few are then nudged about at a finer size, to allow for sheets off the grid, and compared at the original's full size."""
import numpy as np

THUMB, FINE = 8, 32
CELLS = (512, 1024 / 3, 256, 1024 / 6, 128, 1024 / 12, 64, 32)
SHORTLIST = 16


class Sheet:
    def __init__(self, name, pixels):
        self.name, self.pixels = name, pixels
        self.height, self.width = pixels.shape[:2]
        x = pixels.astype(np.float64)
        cut = np.concatenate([x[..., :3] * x[..., 3:] / 255, x[..., 3:]], -1)
        # Channels 0-2: colour as stored; 3-6: colour times alpha, and alpha. Summed so any box is four lookups.
        self.sums = np.zeros((self.height + 1, self.width + 1, 7))
        self.sums[1:, 1:] = np.concatenate([x[..., :3], cut], -1).cumsum(0).cumsum(1)
        self.cells = []

    def shrink(self, x, y, w, h, nx, ny, channels=slice(0, 7)):
        """Average colour of nx * ny equal boxes of the area; x and y may be arrays of positions."""
        x, y = np.atleast_1d(x), np.atleast_1d(y)
        gx = np.clip(x[:, None] + w * np.arange(nx + 1) / nx, 0, self.width)
        gy = np.clip(y[:, None] + h * np.arange(ny + 1) / ny, 0, self.height)
        sums = self.sums[..., channels]
        if not (gx % 1).any() and not (gy % 1).any():       # whole pixels, the usual case: nothing to weigh
            s = sums[gy.astype(int)[:, :, None], gx.astype(int)[:, None, :]]
            return np.diff(np.diff(s, axis=1), axis=2) * (nx * ny / (w * h))
        ix, iy = np.minimum(gx.astype(int), self.width - 1), np.minimum(gy.astype(int), self.height - 1)
        fx, fy = (gx - ix)[:, None, :, None], (gy - iy)[:, :, None, None]
        iy, ix = iy[:, :, None], ix[:, None, :]
        s = ((sums[iy, ix] * (1 - fx) + sums[iy, ix + 1] * fx) * (1 - fy)
             + (sums[iy + 1, ix] * (1 - fx) + sums[iy + 1, ix + 1] * fx) * fy)
        return np.diff(np.diff(s, axis=1), axis=2) * (nx * ny / (w * h))

    def prepare(self):
        """Thumbnails of all cells, once."""
        for w in CELLS:
            for h in CELLS:
                if w > self.width or h > self.height or not 0.25 <= w / h <= 4:
                    continue
                step_x, step_y = (max(v / 2, 32) if v >= 64 else v for v in (w, h))
                x, y = np.meshgrid(np.arange(0, self.width - w + 1, step_x), np.arange(0, self.height - h + 1, step_y))
                x, y = x.ravel(), y.ravel()
                thumbs = np.concatenate([self.shrink(x[i:i + 256], y[i:i + 256], w, h, THUMB, THUMB)
                                         for i in range(0, len(x), 256)])
                self.cells.append((w, h, x, y, _norm(thumbs[..., :3]).astype(np.float32), _norm(thumbs[..., 3:]).astype(np.float32)))


def _norm(x):
    """Flat vectors without their average colour, length 1."""
    x = x - x.mean((-3, -2), keepdims=True)
    x = x.reshape(*x.shape[:-3], -1)
    return x / np.maximum(np.linalg.norm(x, axis=-1, keepdims=True), 1e-3)


def _small(x, nx, ny):
    h, w = x.shape[:2]
    if w < nx or h < ny:
        x = x.repeat(max(nx // w, 1), 1).repeat(max(ny // h, 1), 0)
        h, w = x.shape[:2]
    return x.reshape(ny, h // ny, nx, w // nx, -1).mean((1, 3))


def find(picture, sheets, count=1, least=0.95):
    """Best places, at least `least` times the size, for an RGBA picture: (likeness, likeness of the fine detail, sheet, x, y, width, height), most alike first."""
    x = picture.astype(np.float64)
    height, width = x.shape[:2]
    cut = bool((picture[..., 3] < 128).any())
    x = np.concatenate([x[..., :3] * x[..., 3:] / 255, x[..., 3:]], -1) if cut else x[..., :3]
    channels = slice(3, 7) if cut else slice(0, 3)
    thumb = _norm(_small(x, THUMB, THUMB)).astype(np.float32)
    found = []
    for sheet in sheets:
        for w, h, cx, cy, plain, masked in sheet.cells:
            if w < width * least or h < height * least or not 0.45 < (w / width) / (h / height) < 2.2:
                continue
            score = (masked if cut else plain) @ thumb
            for i in np.argsort(-score)[:SHORTLIST]:
                found.append((score[i], sheet, cx[i], cy[i], w, h))
    found.sort(key=lambda f: -f[0])
    nx, ny = min(width, FINE), min(height, FINE)
    fine = _norm(_small(x, nx, ny))
    near = []
    for _, sheet, cx, cy, w, h in found[:SHORTLIST]:
        for step in (4, 1):
            px, py = (np.arange(-3, 4) * step + v for v in (cx, cy))
            px, py = px[(px >= 0) & (px + w <= sheet.width)], py[(py >= 0) & (py + h <= sheet.height)]
            px, py = (v.ravel() for v in np.meshgrid(px, py))
            score = _norm(sheet.shrink(px, py, w, h, nx, ny, channels)) @ fine
            i = int(np.argmax(score))
            cx, cy = px[i], py[i]
        near.append((score[i], sheet, cx, cy, w, h))
    near.sort(key=lambda f: -f[0])
    out, own = [], {}
    for f in near[:6]:
        # Cells sit on a grid; a pixel or two off it is the thumbnail's error, unless the picture clearly says so.
        _, sheet, px, py, w, h = f
        # A smaller copy can only be compared at its own size.
        mx, my = (n // 2 if size < n * .7 and n > 8 else n for size, n in ((w, width), (h, height)))
        if (mx, my) not in own:
            whole = _small(x, mx, my)
            own[mx, my] = _norm(whole), _norm(_detail(whole))
        plain, fine = own[mx, my]
        gx, gy = (round(v / 32) * 32 if abs(v - round(v / 32) * 32) <= 3 else round(v * 6 / 1024) * 1024 / 6
                  if abs(v - round(v * 6 / 1024) * 1024 / 6) <= 3 else v for v in (px, py))
        best = None
        for x0, y0, bonus in ((px, py, 0), (gx, gy, 0.02)) if (gx, gy) != (px, py) else ((px, py, 0),):
            other = sheet.shrink(x0, y0, w, h, mx, my, channels)[0]
            like, detail = (_norm(other) @ plain).item(), (_norm(_detail(other)) @ fine).item()
            if best is None or like + bonus > best[0]:
                best = like, detail, sheet, float(x0), float(y0), w, h
        if not any(o[2] is best[2] and all(abs(p - q) < 4 for p, q in zip(o[3:], best[3:])) for o in out):
            out.append(best)
    out.sort(key=lambda f: -f[0])
    return out[:count]


def _detail(x):
    """What is left without the soft shapes: the picture minus its 5 x 5 blur."""
    p = np.pad(x, ((2, 2), (2, 2), (0, 0)), "reflect")
    h, w = x.shape[:2]
    rows = p[:h] + p[1:h + 1] + p[2:h + 2] + p[3:h + 3] + p[4:]
    return x - (rows[:, :w] + rows[:, 1:w + 1] + rows[:, 2:w + 2] + rows[:, 3:w + 3] + rows[:, 4:]) / 25
