"""Menu pictures: faces, item icons, the hand, stamps, papers and plaques. The remaster kept many of the disc's names for them and
drew them larger, but cut the sheets with faces and icons into pieces. What it redrew with other contents is left out, such as
the tutorial's pictures, the hearts and the world map."""
import inspect, os
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from . import crop, disc, etc2, unity

LIKE = 0.75
CUT = {"menuback": 140}         # what the remaster has more of at the left than the disc
FADE = 60                       # rows over which that picture takes over from the disc's, of which it lacks the top
RIM = 12                        # pixels around a piece where nothing of the disc's outline must stay
# {disc name: (bundle, picture)}: the whole texture is one picture.
WHOLE = {
    "bonus14": "multimatching_common_tex", "e_seen": "e", "f_seen": "f", "option10": "characterselect", "pomp": "pomp",
    "sheet": "stamp", **{"sta%02d" % i: "stamp" for i in range(9)}, "solo20": "letter_common_tex",
    "solo29": "multimatching_common_tex", "world10": "saveload_common_tex", "world12": "worldmapui_tex.us",
    "world18": ("characterselect_common_tex", "world23"), "world19": "characterselect_common_tex",
    "world20": "characterselect_common_tex", "world22": "monomaneui_common_tex", "world28": "charactermaker_common_tex",
    "world46": "characterselect_common_tex"}
# {disc name: (times as sharp, [(bundle, picture, x, y)])}: pieces, and where they go on the sharper texture; with a width and
# height too if they must be resized for it. The frame and plaques of world27 got wider for wide screens, but only between their
# ends: the last number is how much of either end kept its shape, and the rest is made narrower again.
_FACES, _PLAQUES = "uicommonresource_common_tex", "charactermaker_common_tex"
_ICONS = 3, [("characterselect", "solo30_768_%d" % i, i % 8 * 96, i // 8 * 96) for i in range(40)]
PIECES = {
    "face": (3, [(_FACES, "face_a_%d" % i, i % 8 * 144 + 3, i // 8 * 144 + 3) for i in range(103)]),
    "icon_gc": _ICONS, "solo30": _ICONS,
    "kasoru": (3, [(b, "kasoru_%d" % i, 0, i * 96) for i, b in enumerate((
        "multimatching", "charactermaker_common_tex", "multimatching", "tutorial_common_tex", "shop_common_tex",
        "monomaneui_common_tex", "tutorial_common_tex", "terms_common_tex"))]),
    "option01": (2.25, [("characterselect", "option1_%d" % i, i * 72, 0) for i in range(2)]),
    "solo5": (2.25, [("charactermaker_common_tex", "solo5_%d" % i, i % 2 * 486, i // 2 * 486) for i in range(4)]),
    "solo22": (2.25, [("letter_common_tex", "solo22_0", 4, 0), ("letter_common_tex", "solo22_1", 417, 4)]),
    "solo24": (2.25, [("letter_common_tex", "solo24_0", 9, 5), ("letter_common_tex", "solo24_1", 384, 5)]),
    "cc_logo02": (2.25, [("titleui_tex.us", "cc_logo02_0", 181, 6), ("titleui_tex.us", "cc_logo02_1", 181, 132)]),
    "crystal": (2.55, [("keyboard_common_tex", "crystal_%d" % i, i * 81 + (i > 0) - (i == 0), 0) for i in range(8)]),
    "menuback": (2.595, [("menuback", "menuback", 0, 154)]),
    "world27": ((3, 2.25), [
        (_PLAQUES, "world27_0", 0, 0, 1248, 594, 150), (_PLAQUES, "world27_2", 5, 601, 721, 82, 100),
        (_PLAQUES, "world27_3", 769, 597, 120, 82), (_PLAQUES, "world27_4", 896, 601, 145, 59),
        (_PLAQUES, "world27_5", 2, 690, 832, 139, 125), ("characterselect", "world27_5", 6, 829, 974, 124, 145)]),
    "world30": (2.25, [("friend_common_tex", "save_num_year_%d" % i, i * 54 - 46, 1) for i in range(1, 10)])}


def rules():
    """What the table depends on."""
    return inspect.getsource(learn) + repr((LIKE, sorted(WHOLE.items()), sorted(PIECES.items()), sorted(CUT.items())))


def bundles(archive):
    wanted = {b if isinstance(b, str) else b[0] for b in WHOLE.values()} | {p[0] for _, pieces in PIECES.values() for p in pieces}
    return sorted(n for n in archive.namelist() if n.startswith("assets/Android/") and n.rsplit("/", 1)[-1] in wanted)


def originals(folder):
    """{file name of the first pass: texture} of the menu textures that have a counterpart."""
    out, seen = {}, set()
    for where in disc.menus(folder):                            # each language has its own copy; few differ
        for t in disc.loose(folder, where, (".tex", ".ptx")):
            if t["name"] in WHOLE.keys() | PIECES.keys() and (t["raw"], t.get("palette")) not in seen:
                seen.add((t["raw"], t.get("palette")))
                if "indexed" in t:
                    t["picture"], t["files"] = disc.menu_picture(t)
                elif t["format"] in (disc.RGBA8, disc.CMPR):
                    t["picture"], t["files"] = disc.picture(t), [disc.file_name(t)]
                else:
                    continue
                out[t["files"][0]] = t
    return out


def _sheets(archive, wanted, threads):
    """{(bundle, sheet): picture} with rows from the top."""
    paths = {path.rsplit("/", 1)[-1]: path for path in bundles(archive)}

    def one(bundle):
        return [((bundle, t[0]), etc2.decode(t[4], t[1], t[2], etc2.FORMATS[t[3]])[::-1])
                for t in unity.textures(archive.read(paths[bundle])) if (bundle, t[0]) in wanted]
    with ThreadPoolExecutor(threads) as pool:
        return dict(p for some in pool.map(one, sorted({b for b, _ in wanted})) for p in some)


def _enlarged(x, width, height):
    return x.astype(float) if x.shape[:2] == (height, width) else crop.resample(x, 0, 0, x.shape[1], x.shape[0], width, height)


def _compose(original, place, sheets):
    """`original` enlarged, with the remaster's pieces on it."""
    width, height, *pieces = place
    out = _enlarged(original, width, height)
    # What the sheets have beside a piece that is cut out along its outline must not come along.
    room = crop.resample(_near(original[..., 3:] > 0), 0, 0, original.shape[1], original.shape[0], width, height)[..., 0].clip(0, 1)
    for *_, to_x, to_y, w, h in pieces:
        if original[..., 3].min() < 255:
            out[max(to_y - RIM, 0):to_y + h + RIM, max(to_x - RIM, 0):to_x + w + RIM, 3] = 0
    for bundle, sheet, x, y, w, h, to_x, to_y, to_w, to_h in pieces:
        part = sheets[bundle, sheet][y:y + h, x:x + w]
        if original[..., 3].min() < 255:
            part = _trimmed(part)
        new = crop.resample(part, 0, 0, w, h, to_w, to_h).clip(0, 255)
        spot = out[to_y:to_y + to_h, to_x:to_x + to_w]
        new[..., 3] *= room[to_y:to_y + to_h, to_x:to_x + to_w]
        share = np.ones((to_h, 1, 1))
        if original[..., 3].min() == 255 and to_y:
            share[:FADE, 0, 0] = (np.arange(FADE) + .5) / FADE
        spot[:] = spot * (1 - share) + new * share
    return out


def _trimmed(piece):
    """The piece without what its outermost pixels have of the neighbouring picture: whatever nothing further in belongs to."""
    piece = piece.copy()
    for side in (piece, piece[::-1], piece.swapaxes(0, 1), piece[:, ::-1].swapaxes(0, 1)):
        if len(side) > 1:
            inner = np.pad(side[1, :, 3] > 0, 1)
            side[0, ~(inner[:-2] | inner[1:-1] | inner[2:]), 3] = 0
    return piece


def _near(seen):
    wide = np.pad(seen[..., 0], 1)
    return np.max([np.roll(wide, (i, j), (0, 1)) for i in (-1, 0, 1) for j in (-1, 0, 1)], 0)[1:-1, 1:-1, None].astype(float)


def _levels(picture):
    """The picture, half and a quarter of it: menus are never drawn much smaller. Colours count by how visible they are."""
    out = [picture]
    for _ in range(2):
        x = out[-1][:out[-1].shape[0] // 2 * 2, :out[-1].shape[1] // 2 * 2]
        if not x.size:
            break
        x = x.reshape(x.shape[0] // 2, 2, x.shape[1] // 2, 2, 4)
        a = x[..., 3:] + .01
        out.append(np.concatenate([(x[..., :3] * a).sum((1, 3)) / a.sum((1, 3)), x[..., 3:].mean((1, 3))], -1))
    return [np.clip(np.rint(x), 0, 255).astype(np.uint8) for x in out]


def learn(archive, old, tell):
    """{"": places}; a place is [width, height, *[bundle, sheet, x, y, width, height, and these four on the texture]], or a reason."""
    there = {}
    for path in bundles(archive):
        bundle = path.rsplit("/", 1)[-1]
        sizes = {t[0]: t[2] for t in unity.textures(archive.read(path)) if t[3] in etc2.FORMATS}
        for name, whole, sheet, (x, y, w, h), (ox, oy) in unity.sprites(archive.read(path)):
            if sheet in sizes:
                left, top, right, bottom = round(x), round(sizes[sheet] - y - h), round(x + w), round(sizes[sheet] - y)
                there[bundle, name] = (round(whole[0]), round(whole[1]),
                                       [bundle, sheet, left, top, right - left, bottom - top, round(ox), round(whole[1] - oy - h)])
    places = {}
    for file, t in old.items():
        name = t["name"]
        if name in WHOLE:
            bundle = WHOLE[name]
            width, height, piece = there[(bundle, name) if isinstance(bundle, str) else bundle]
            pieces = [[*piece, *piece[4:6]]]
        else:
            scale, wanted = PIECES[name]
            across, down = scale if isinstance(scale, tuple) else (scale, scale)
            width, height, pieces = round(t["width"] * across), round(t["height"] * down), []
            for b, n, x, y, *size in wanted:
                p = list(there[b, n][2])
                if size:                                # the sprite's empty rim, if it has one, is resized with it
                    more = size[0] / there[b, n][0], size[1] / there[b, n][1]
                    p[6:] = x + round(p[6] * more[0]), y + round(p[7] * more[1]), round(p[4] * more[0]), round(p[5] * more[1])
                else:
                    p[6:] = p[6] + x, p[7] + y, p[4], p[5]
                left = CUT.get(name, max(-p[6], 0))     # nothing may stick out, by which a resized piece never does
                if left:
                    p[2], p[4], p[6], p[8] = p[2] + left, p[4] - left, max(p[6], 0), p[8] - left
                if size[2:]:
                    end, wide = size[2], round(size[2] * across / down)
                    pieces += [[*p[:4], end, p[5], *p[6:8], wide, p[9]],
                               [*p[:2], p[2] + end, p[3], p[4] - 2 * end, p[5], p[6] + wide, p[7], p[8] - 2 * wide, p[9]],
                               [*p[:2], p[2] + p[4] - end, p[3], end, p[5], p[6] + p[8] - wide, p[7], wide, p[9]]]
                else:
                    pieces.append(p)
        if name == "face":                      # the title's and the world map's sheet has only the first four rows
            pieces = [p for p in pieces if p[7] < height]
        if any(p[6] >= width or p[7] >= height for p in pieces):        # another picture with this name
            places[file] = "no match found"
            continue
        for p in pieces:
            if p[4:6] == p[8:]:
                p[4] = p[8] = min(p[4], width - p[6])
                p[5] = p[9] = min(p[5], height - p[7])
            elif p[6] + p[8] > width or p[7] + p[9] > height:
                raise ValueError("a piece of %s sticks out" % name)
        places[file] = [width, height, *pieces]
    sheets = _sheets(archive, {tuple(p[:2]) for place in places.values() if not isinstance(place, str) for p in place[2:]}, 4)
    for i, (file, place) in enumerate(places.items()):
        if isinstance(place, str):
            continue
        t = old[file]
        new = crop.resample(_compose(t["picture"], place, sheets), 0, 0, *place[:2], t["width"] * 3, t["height"] * 3)
        new = new.reshape(t["height"], 3, t["width"], 3, 4).mean((1, 3))
        like = crop._alike(*(x[..., :3] * (x[..., 3:] / 255) for x in (new, t["picture"].astype(float))))
        if like < LIKE:                                 # another language, or another picture of this name
            places[file] = "no match found"
        tell((i + 1) / len(places))
    return {"": places}


def make(archive, old, looks, out, threads, tell):
    """Writes the files; returns how many textures were replaced."""
    folder = os.path.join(out, "menus")
    os.makedirs(folder, exist_ok=True)
    for f in os.listdir(folder):
        if f.startswith("tex1_") and f.endswith(".dds"):
            os.remove(os.path.join(folder, f))
    places = {f: p for f, p in looks[""].items() if not isinstance(p, str) and f in old}
    sheets = _sheets(archive, {tuple(p[:2]) for place in places.values() for p in place[2:]}, threads)

    def write(item):
        file, place = item
        steps = _levels(_compose(old[file]["picture"], place, sheets))
        # Two pictures, for the two times that the game draws it: disc.menu_picture says which colours are where.
        passes = ((0, 0, 0, 1), (2, 2, 2, 3)) if len(old[file]["files"]) == 2 else ((0, 1, 2, 3),)
        for name, channels in zip(old[file]["files"], passes):
            with open(os.path.join(folder, name + ".dds"), "wb") as f:
                f.write(crop.dds([step[..., channels] for step in steps]))
    with ThreadPoolExecutor(threads) as pool:
        for i, _ in enumerate(pool.map(write, places.items())):
            tell((i + 1) / len(places))
    return {"": len(places)}
