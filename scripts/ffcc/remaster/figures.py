"""Characters, monsters, props and weapons. The remaster kept the disc's names for them and drew each at twice the size; one that
is not square was padded to a square. The colours of a monster are a letter: the disc's m040_root_b.tex holds what the remaster
calls m040_1b. A monster that has one colour on the disc and more in the remaster wears the next one on return visits."""
import collections, inspect, os, re, zipfile
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from . import astc, crop, disc, match, unity

BUNDLES = r"assets/Android/[cfmnw]\d{3}"
LIKE = 0.8
APART = 22                      # in brightness steps, for a spot of 4 x 4 pixels to count as something else
RECOLOURED = "every"            # the folder in variants/ that goes for every level
# The dragon zombie's wings are cut out in another way, which hides the likeness from the search.
PLACES = {("m021_root.tex", "m021_1"): ("m021", "m021_1")}
# Leaves of trees that the remaster drew anew: other leaves in a clump of the same shape, with outlines of their own. It has
# only one layer for the first tree; the disc's second one is the last tree's.
REDRAWN = {("f028_root.tex", "f028_1"): ("f028", "f028_1"), ("f028_root.tex", "f028_2"): ("f094", "f094_2"),
           **{(f + "_root.tex", f + n): (f, f + n) for f in ("f084", "f094") for n in ("_1", "_2")}}


def rules():
    """What the table depends on."""
    return "".join(map(inspect.getsource, (_places, _search, learn, bundles, crop._alike))) + repr((LIKE, BUNDLES, PLACES, REDRAWN))


def bundles(archive):
    return sorted(n for n in archive.namelist() if re.fullmatch(BUNDLES, n))


def originals(folder):
    """{file name: texture} of all characters, monsters, props and weapons."""
    different = {}                      # most are on the disc several times, and hashing is slow
    for t in disc.loose(folder, "char", ".tex") + disc.loose(folder, "mrg", ".mrg"):
        if re.match(r"[cfmnw]\d{3}", t["name"]) and t["format"] is not None:
            different.setdefault((t["raw"], t["width"], t["height"], t["format"]), t)
    return {disc.file_name(t): t for t in different.values()}


def _picture(t):
    name, w, h, fmt, data = t
    return astc.decode(data, w, h, unity.ASTC[fmt], unity.ASTC[fmt])[::-1]


def _mend(new, plain, original, painted):
    """`new` with the disc's own pixels wherever the remaster has something else in that place: an eye that it draws by itself
    and left out of the face, or a trim it moved. `plain` is the same as `new` in the disc's colours."""
    height, width = original.shape[:2]
    scale, seen, old = plain.shape[0] // height, original[..., 3] > 127, original[..., :3].astype(float)
    now = plain[..., :3].astype(float).reshape(height, scale, width, scale, 3).mean((1, 3))
    if not seen.any():
        return new, 0
    now = (now - now[seen].mean(0)) * np.clip(old[seen].std(0) / np.maximum(now[seen].std(0), 1), .7, 1.4) + old[seen].mean(0)
    apart = ((now - old) * seen[..., None]).mean(-1).reshape(height // 4, 4, width // 4, 4).mean((1, 3))
    wrong = np.abs(apart) > APART
    if not wrong.any():
        return new, 0
    wide = np.pad(wrong, 1)
    wide = np.max([np.roll(wide, (i, j), (0, 1)) for i in (-1, 0, 1) for j in (-1, 0, 1)], 0)[1:-1, 1:-1].astype(float)
    share = crop.resample(wide[..., None], 0, 0, width // 4, height // 4, width * scale, height * scale).clip(0, 1)
    if painted:
        pairs = crop.lesson(original, new)
        original = crop.tint(original, pairs) if len(pairs) > 50 else original
    own = original.astype(float) if original.shape == new.shape else crop.resample(original, 0, 0, width, height, width * scale, height * scale)
    return np.clip(new * (1 - share) + own * share, 0, 255), wide.mean()


def _places(picture, original):
    """(likeness, x, y, width, height) wherever `original` may lie on `picture`, which is a whole number of times as sharp."""
    height, width = original.shape[:2]
    seen, best = original[..., 3:] / 255., (-1,)
    old, small = original[..., :3] * seen, max(min(width, height) // 16, 1)
    rough = old.reshape(height // small, small, width // small, small, 3).mean((1, 3))
    veil = seen.reshape(height // small, small, width // small, small, 1).mean((1, 3))
    for scale in (2, 4, 8):
        h, w = picture.shape[0] // scale, picture.shape[1] // scale
        if h < height or w < width:
            break
        new = picture[..., :3].reshape(h, scale, w, scale, 3).mean((1, 3))
        coarse = new.reshape(h // small, small, w // small, small, 3).mean((1, 3))
        step, spots = max(16 // small, 1), []
        for y in range(0, h // small - height // small + 1, step):
            for x in range(0, w // small - width // small + 1, step):
                part = coarse[y:y + height // small, x:x + width // small]
                spots.append((crop._alike(part * veil, rough * veil / np.maximum(veil, .01)), x * small, y * small))
        for _, x, y in sorted(spots, reverse=True)[:3]:
            part, visible = new[y:y + height, x:x + width], seen[..., 0] > .5
            like = crop._alike(part[visible], original[visible][..., :3].astype(float)) if visible.any() else 0
            best = max(best, (like, x * scale, y * scale, width * scale, height * scale))
    return best


def _search(item):
    """The places of one figure's textures, and the pictures of its next colour."""
    obb, figure, there, textures, single = item
    with zipfile.ZipFile(obb) as archive:
        pictures = {(b, n): _picture(next(x for x in unity.textures(archive.read(b)) if x[0] == n)) for b, n in there}
    out = []
    for file, t in textures:
        original = disc.picture(t) if min(t["width"], t["height"]) >= 8 else None
        if original is None or t["name"][4:5] == "g":           # g: where it shines, which the remaster does in another way
            out.append((file, "unsupported format", None))
            continue
        given = PLACES.get((t["file"], t["name"])) or REDRAWN.get((t["file"], t["name"]))
        number = re.sub(r"^.{4}m?(_\w)?.*", r"\1", t["name"].lower())
        # Its own picture if it has one; else it shares another's.
        own = [k for k in pictures if re.fullmatch(figure + (number if number != "_1" else "(_1)?") + "(_?[a-j])?", k[1].lower())]
        best = max([(*_places(pictures[k], original), k) for k in own] or [(-1,)])
        if given:
            given = "assets/Android/" + given[0], given[1]
            best = (1, 0, 0, *pictures[given].shape[1::-1], given)
        elif best[0] < LIKE:
            best = max([best, *((*_places(pictures[k], original), k) for k in pictures if k not in own)], key=lambda m: m[0])
        if best[0] < LIKE:
            out.append((file, "no match found", None))
            continue
        bundle, name = best[-1]
        other = None
        if single:
            other = next((k[1] for end in ("b", "_1b", "_b") for k in pictures
                          if k == (bundle, k[1]) and k[1].lower() == name.lower() + end and pictures[k].shape == pictures[bundle, name].shape), None)
            if other is None and re.fullmatch(r".*_[a-z]", name):
                other = next((k[1] for k in pictures if k == (bundle, name + "b")), None)
        out.append((file, [bundle.rsplit("/", 1)[-1], name, *best[1:-1]], other))
    return out


def learn(archive, old, tell):
    """{"": places, "variants": places}; a place is [bundle, picture, x, y, width, height], or the reason there is none."""
    there, textures = collections.defaultdict(list), collections.defaultdict(list)
    several = {m[1] for t in old.values() for m in [re.match(r"(m\d{3})_root_[b-z]\.tex", t["file"])] if m}
    for file, t in old.items():
        textures[t["name"][:4].lower()].append((file, t))
    for b in bundles(archive):
        for name, _, _, fmt, _ in unity.textures(archive.read(b)):
            if fmt in unity.ASTC and re.fullmatch(r"[cfmnw]\d{3}(_?[0-9a-f]|_?m|_\d[g-j])*", name.lower()):
                there[name[:4].lower()].append((b, name))
    for (_, name), (b, n) in REDRAWN.items():
        if ("assets/Android/" + b, n) not in there[name[:4]]:
            there[name[:4]].append(("assets/Android/" + b, n))
    jobs = [(archive.filename, f, there[f], textures[f], f[0] == "m" and f not in several) for f in textures]
    places, painted = {}, {}
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 2) // 2)) as pool:
        for i, found in enumerate(pool.map(_search, jobs)):
            for file, place, other in found:
                places[file] = place
                if other:
                    painted[file] = [other, *place]
            tell((i + 1) / len(jobs))
    return {"": places, "variants": painted}


def make(archive, old, looks, out, threads, tell):
    """Writes the files; returns how many for each look."""
    jobs = collections.defaultdict(list)
    for file, place in looks[""].items():
        if not isinstance(place, str) and file in old:
            jobs[place[0]].append((file, "characters", None, *place[1:]))
    for file, (paint, bundle, *place) in looks.get("variants", {}).items():
        if file in old:
            jobs[bundle].append((file, os.path.join("variants", RECOLOURED), paint, *place))
    for folder in ("characters", os.path.join("variants", RECOLOURED)):
        folder = os.path.join(out, folder)
        os.makedirs(folder, exist_ok=True)
        for f in os.listdir(folder):
            if f.startswith("tex1_") and f.endswith(".dds"):
                os.remove(os.path.join(folder, f))
    # Pictures are quicker to decode by the dozen, and separate processes do not wait for each other.
    parts, names = [], sorted(jobs)
    for i in range(0, len(names), 12):
        parts.append((archive.filename, out, [
            (b, [(*w, old[w[0]]) for w in jobs[b]]) for b in names[i:i + 12]]))
    with ProcessPoolExecutor(threads) as pool:
        for i, _ in enumerate(pool.map(_write, parts)):
            tell((i + 1) / len(parts))
    return {look: len(looks[look]) - sum(isinstance(p, str) for p in looks[look].values()) for look in looks}


def _write(item):
    obb, out, jobs = item
    stored = {}
    with zipfile.ZipFile(obb) as archive:
        for bundle, wanted in jobs:
            names = {n for w in wanted for n in w[2:4]}
            for t in unity.textures(archive.read("assets/Android/" + bundle)):
                if t[0] in names:
                    stored[bundle, t[0]] = t
    pictures = {}
    for block in {unity.ASTC[t[3]] for t in stored.values()}:
        some = [k for k, t in stored.items() if unity.ASTC[t[3]] == block]
        pictures.update(zip(some, astc.decode_all([(stored[k][4], *stored[k][1:3]) for k in some], block, block)))
    for bundle, wanted in jobs:
        sheets = {n: match.Sheet(n, p[::-1]) for (b, n), p in pictures.items() if b == bundle}
        for file, folder, paint, name, *place, t in wanted:
            soft = t["format"] != disc.CMPR
            original, (x, y, w, h) = disc.picture(t), place
            redrawn = (t["file"], t["name"]) in REDRAWN
            new = crop.cut(original, soft, sheets[name], *place, paint=sheets.get(paint), alone=True, redrawn=redrawn)
            if not redrawn:
                new = _mend(new, sheets[name].pixels[y:y + h, x:x + w], original, paint)[0]
            steps = crop.levels(new, soft)
            with open(os.path.join(out, folder, file + ".dds"), "wb") as f:
                f.write(crop.dds(steps))
