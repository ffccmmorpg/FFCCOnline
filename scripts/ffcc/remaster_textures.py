#!/usr/bin/env python3
"""Makes a pack of sharper scenery textures from your own copies of the game.

    python remaster_textures.py <remaster .obb> <disc folder> <game's user folder> [--area river-belle]

Where every texture is in the remaster is known already (remaster/known), so this only cuts them out. After a change to an
area or to the search, make the table again with --learn; that takes minutes.

The .obb is the large data file of the Android version of FINAL FANTASY CRYSTAL CHRONICLES Remastered Edition; the
disc folder is the extracted GameCube disc the port already uses (it has a "files" folder inside); the user folder is
the one with the port's Config.toml. The pack goes to <user folder>/texture_replacements/<area>, and a level's
look on return visits, in a later year, to texture_replacements/variants/<area>; delete the folders to be rid of them. The characters that only the remaster has go to
<user folder>/looks. Textures without a sharper version in the remaster are left out, and the game uses its own for them.

Needs Python 3.9 or later with numpy. Nothing is downloaded, and none of the input files are changed."""
import argparse, hashlib, inspect, json, os, re, sys, zipfile
from concurrent.futures import ThreadPoolExecutor

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
try:
    import numpy as np
except ImportError:
    sys.exit("This needs numpy. Install it with:  python -m pip install numpy")
from remaster import astc, crop, disc, figures, fonts, looks, match, menus, unity

_LEAVES, _GROUND, _PLANTS = ("tex_stg023map001_plant001_alpha", "tex_stg023map001_ground000", "tex_stg023map000_plant002_alpha")
_THIRD = 1024 / 6

# Scenery missing from the repainted sheets, and the textures whose change of colours it follows.
TINTS = {
    "mushroom-forest": ((("k_jimen01_b", "k_jimen01a", "k_jimen02_", "k_moyasi", "k_kinoko_wall05b", "ik_kinoko_jimen"),
                         ("k_jimen02_", "k_jimen01_half", "k_corner", "k_kinoko_wall05")),),
    "selepation-cave": ((("tk_syo_", "tk_doukutu_0", "tk_doukutu_13", "tk_doukutu_2", "tk_doukutu_3", "tk_doukutu_4",
                          "tk_doukutu_6", "tk_doukutu_7", "tk_doukutu_87"),
                         ("tk_syo_", "tk_doukutu_1", "tk_doukutu_2", "tk_doukutu_3", "tk_doukutu_4", "tk_doukutu_5",
                          "tk_doukutu_6")),),
    "veo-lu-sluice": ((("tkk_suimon_42a", "tkk_suimon_92", "k_kusa1b", "tkk_suimon_89",
                        "tkk_suimon_91", "tkk_suimon_29", "tkk_suimon_74", "tkk_boss_0", "tkk_boss_11",
                        "tkk_boss_34", "kusa00_2"),
                       ("tkk_boss_", "tk_suimon_02", "tkk_suimon_02", "tkk_suimon_03", "tkk_suimon_106", "tkk_suimon_112",
                        "tkk_suimon_27", "tkk_suimon_5", "tkk_suimon_98")),),
}
# To add an area: name its disc maps and the bundles holding its sheets, look through the --review pictures, and list
# what matched wrongly under "skip" and what was missed (or redrawn too much to recognise) under "places".
AREAS = {
    "river-belle": {
        "title": "River Belle Path",
        "maps": ("stg023/map000", "stg023/map001"),
        "bundles": ("stg023map000", "stg023map001"),
        # Water and shadows are drawn differently in the remaster; the others have no true counterpart.
        "skip": ("suimenbump", "kawa_anim", "k_kawa", "ki_kageanim", "k_jimkumo1", "k_mizugra", "sikaku_kage",
                 "k_white1", "k_black1", "k_niji", "k_jimen1b",
                 "k_sky1"),                 # packed too tightly in the remaster: larger, but blocky
        "places": {
            "tree14": (_LEAVES, 0, 0, 256, 256), "tree13": (_LEAVES, 256, 0, 256, 256),
            "tree10": (_LEAVES, 256, 256, 256, 256), "tree15": (_LEAVES, 512, 256, 256, 256),
            "tree16": (_LEAVES, 0, 512, 256, 256), "tree17": (_LEAVES, 256, 512, 256, 256),
            "st_kusac": (_LEAVES, 0, 768, 256, 256), "k_kusa1b": (_LEAVES, 768, 768, 256, 256),
            "k_jimen6": ("tex_stg023map000_ground000_alpha", 0, 256, 256, 256),
            "k_iwahada10": (_GROUND, 768, 768, 128, 128), "k_iwahada11": (_GROUND, 512, 768, 128, 128),
            "k_iwahada9": ("tex_stg023map001_ground011_alpha", 2 * _THIRD, 4 * _THIRD, _THIRD, _THIRD),
            "k_koiwa1": (_PLANTS, 640, 128, 128, 128),
        },
        "season": 41,
        "tint": ((("k_wallover1",), ("k_iwahada7", "k_iwahada8", "k_iwahada9")),),
    },
}
# stage on the disc and in the remaster, number of maps, and the stage with the same level in its other season, if repainted
for _name, _title, _stage, _maps, _season, *_skip in (
        ("goblin-wall", "Goblin Wall", 24, 3, None),
        ("cathuriges", "The Mine of Cathuriges", 3, 4, 37, "h_ta10", "h_ta_senro"),
        ("mushroom-forest", "The Mushroom Forest", 16, 2, 40, "k_kinoko_02b", "k_texanim001"),
        ("tida", "Tida", 25, 3, None),
        ("moschet-manor", "Moschet Manor", 26, 8, None),
        ("veo-lu-sluice", "Veo Lu Sluice", 29, 3, 47),
        ("daemons-court", "Daemon's Court", 28, 2, 46, "m015_2", "ok01"),
        ("selepation-cave", "Selepation Cave", 27, 3, 45, "a_sy_fusya05"),
        ("kilanda", "Kilanda", 15, 3, None),
        ("conall-curach", "Conall Curach", 2, 4, 36),
        ("rebena-te-ra", "Rebena Te Ra", 30, 3, None),
        ("lynari-desert", "Lynari Desert", 14, 3, 38, "bossfuchi"),
        ("mount-vellenge", "Mount Vellenge", 31, 3, None)):
    AREAS[_name] = {"title": _title, "maps": tuple("stg%03d/map%03d" % (_stage, m) for m in range(_maps)),
                    "bundles": tuple("stg%03dmap%03d" % (_stage, m) for m in range(_maps)),
                    "skip": ("suimen", "kage", "k_marukage", "sikaku_kage", "k_shadow", *_skip), "places": {}, "season": _season,
                    "tint": TINTS.get(_name, ())}
_OPENING, _FINALE = "tex_stg001map003_", "tex_stg032map00"
for _name, _title, _maps, _skip, _places in (
        ("towns", "Towns", {4: 1, 5: 1, 6: 1, 7: 1, 8: 1, 9: 1, 10: 2, 11: 2}, ("k_sky2", "kibako01", "kadan_box", "testha6", "glow0", "kusa01", "kusa02", "gaketotuti", "k_kawa4", "k_takasaku_kage"), {}),
        # glow0: rounder and wider; kusa01, kusa02, gaketotuti, k_kawa4: other outlines, which show against what is beside them.
        # yosora: the stars all but gone; testha6: a bush without its flowers; the mini ones are shadows, which must stay soft.
        ("other-places", "Other places", {1: 4, 17: 1, 32: 6, 34: 3},
         ("k_sky2", "yosora", "testha6", "jimen_fuchi", "mini_tree", "w_sky1", "m4_kusa30_256"), {
            "op_sky000": (_OPENING + "sky000", 0, 0, 256, 256), "op_sky004": (_OPENING + "sky002", 0, 0, 1024, 1024),
            "b_gake": ("tex_stg017map000_ground000", 0, 0, 512, 1024),
            "m3_sutendo00": (_FINALE + "3_building000", 0, 0, 1024, 1024),
            "m4_jim_kumo01": ("mat_stg032map004_runway000_alpha", 0, 0, 512, 512),
            "m4_jim_kumo10": (_FINALE + "4_cloud_shadow000_alpha", 0, 0, 512, 512),
            "m4_jim_kumo20": ("mat_stg032map004_runway001_alpha", 0, 0, 512, 512)})):
    AREAS[_name] = {"title": _title, "maps": tuple("stg%03d/map%03d" % (s, m) for s, n in _maps.items() for m in range(n)),
                    "bundles": tuple("stg%03dmap%03d" % (s, m) for s, n in _maps.items() for m in range(n)),
                    "skip": ("suimen", "kage", "k_marukage", "sikaku_kage", "k_shadow", *_skip), "places": _places, "season": None, "tint": ()}
# Redrawn too much for the search; where they are was read from the remaster's scenery, whose triangles are the disc's.
_CELLAR, _ROSES = "tex_stg027map002_ground005_alpha", "tex_stg026map003_building000_alpha"
AREAS["cathuriges"]["places"].update(h_bom4=("tex_stg003map000_building001_a", 0, 768, 256, 256),
                                     h_bom5=("tex_stg003map000_building001_a", 0, 512, 256, 256))
AREAS["moschet-manor"]["places"].update(bara1=(_ROSES, 256, 256, 128, 128), tuta_ha01=(_ROSES, 384, 256, 128, 128))
AREAS["selepation-cave"]["places"].update(tk_doukutu_37=(_CELLAR, 0, 256, 512, 256), tk_doukutu_41=(_CELLAR, 0, 0, 512, 256))
AREAS["mount-vellenge"]["places"].update(ik_outnuki=("tex_stg031map000_ground007_alpha", 0, 0, 1024, 1024))
# Found by the search, but another number of tiles, a piece of door and a highlight that moved.
AREAS["moschet-manor"]["skip"] += ("hole_yuka_hoso_line", "rami_danro_kakoi01")
AREAS["cathuriges"]["skip"] += ("h_bom1",)
# Not places: made by their own module, which has learn(), make() and what they are made from.
AREAS["characters"] = {"title": "Characters, monsters and weapons", "own": figures, "season": "recoloured monsters"}
AREAS["menus"] = {"title": "Menus", "own": menus, "season": None}
AREAS["fonts"] = {"title": "Letters", "own": fonts, "season": None}
# Not textures of the disc: whole characters that only the remaster has. Nothing is searched for, so there is no table.
AREAS["looks"] = {"title": "New looks for the players", "models": looks, "season": None}
LIKE, DETAIL = 0.78, 0.5        # least likeness of the whole picture, and of its fine detail, to count as the same one
SEASONAL = (LIKE, DETAIL), (0.7, 0.39), (0.9, 0.3)      # the same, for a sheet that the season repainted
LARGER = 1.3                    # least gain in area that is worth a replacement


def sheets(archive, bundles, pool, prepare=True, tell=lambda share: None, only=None):
    found = {}
    for bundle in bundles:
        for name, w, h, fmt, data in unity.textures(archive.read("assets/Android/" + bundle)):
            if (only is None or name in only) and fmt in unity.ASTC and min(w, h) >= 64 and not any(k in name for k in ("normal", "nomal", "mask")):
                found.setdefault(name, (w, h, unity.ASTC[fmt], data))

    def load(item):
        name, (w, h, block, data) = item
        sheet = match.Sheet(name, astc.decode(data, w, h, block, block)[::-1])
        if prepare:
            sheet.prepare()
        return name, sheet
    out = {}
    for name, sheet in pool.map(load, found.items()):
        out[name] = sheet
        tell(len(out) / len(found))
    return out


def _layout(name):
    """A sheet's name without its stage number: the seasons' sheets differ in nothing else."""
    return re.sub(r"stg\d+", "", name).replace("wall001", "wall01")


def season_bundles(archive, area):
    names = {n.rsplit("/", 1)[-1] for n in archive.namelist()}
    return [b for b in ("stg%03dmap%03d" % (area["season"], m) for m in range(len(area["maps"]))) if b in names]


def seasons(archive, area, found, pool):
    """{sheet name: the same sheet in the other season}, only for those that were painted anew."""
    other = sheets(archive, season_bundles(archive, area), pool, prepare=False)
    # One season may share a sheet between the maps where the other has one for each: then the first map's will do.
    loose = {}
    for n in sorted(other):
        loose.setdefault(re.sub(r"map\d+", "", _layout(n)), other[n])
    other = {_layout(n): s for n, s in other.items()}
    out = {}
    for name, sheet in found.items():
        new = other.get(_layout(name)) or loose.get(re.sub(r"map\d+", "", _layout(name)))
        if new and new.pixels.shape == sheet.pixels.shape and (new.pixels != sheet.pixels).any():
            out[name] = new
    return out


def choose(t, picture, area, found, painted):
    """(sheet, x, y, w, h), or the reason there is none."""
    place = area["places"].get(t["name"])
    if place:
        sheet = found.get(place[0])
        if sheet is None or place[1] + place[3] > sheet.width or place[2] + place[4] > sheet.height:
            return "no match found"
        return (sheet, *place[1:])
    good = [m for m in match.find(picture, found.values(), 6, 0.45 if painted else 0.95) if any(
        m[0] >= a and m[1] >= b for a, b in (SEASONAL if painted and m[2].name in painted else ((LIKE, DETAIL),)))]
    if not good:
        return "no match found"
    # Some tiles are on several sheets of which the season repainted only one.
    good = [m for m in good if m[2].name in painted and m[0] >= good[0][0] - 0.2] or good
    good = [m for m in good if m[0] >= good[0][0] - 0.05]
    # The season painted the same tile a little differently for each map: take neighbours from one sheet, the first map's.
    first = min((m[2].name for m in good), default="") if painted else None
    best = max(good, key=lambda m: (round(m[5] * m[6] / 500), m[2].name == first, m[0]))
    if best[2].name not in painted and best[5] * best[6] < LARGER * t["width"] * t["height"]:
        return "not larger in the remaster"
    return best[2:]


# Where the search found every texture, so that nobody has to wait for it: names and positions only, one file for each
# area, made with --learn. They are right only for the very same pictures on both sides.
KNOWN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "remaster", "known")


REPORT = "Please report this where you got the port, together with this text, so that it can be added."


def rules(area):
    """Tells whether a table is older than the search. The setup is not built with such a table."""
    if "own" in area:
        return hashlib.sha256(area["own"].rules().replace("\r\n", "\n").encode()).hexdigest()[:16]
    text = "".join(map(inspect.getsource, (match, choose, crop.fit))) + repr((LIKE, DETAIL, SEASONAL, LARGER)) + repr(
        [area[k] for k in ("bundles", "skip", "places", "season")])
    return hashlib.sha256(text.replace("\r\n", "\n").encode()).hexdigest()[:16]


def stale():
    """The areas whose table has to be made again."""
    out = []
    for name, area in AREAS.items():
        if "models" in area:
            continue
        try:
            with open(os.path.join(KNOWN, name + ".json"), encoding="utf8") as f:
                if json.load(f)["rules"] == rules(area):
                    continue
        except (OSError, ValueError, KeyError):
            pass
        out.append(name)
    return out


def contents(archive, area):
    if "own" in area:
        return {b.rsplit("/", 1)[-1]: "%08x" % archive.getinfo(b).CRC for b in area["own"].bundles(archive)}
    bundles = [*area["bundles"], *(season_bundles(archive, area) if area["season"] else ())]
    return {b: "%08x" % archive.getinfo("assets/Android/" + b).CRC for b in bundles}


def known(name, title, bundles, originals):
    """The area's table, once both sides are what it was made from."""
    with open(os.path.join(KNOWN, name + ".json"), encoding="utf8") as f:
        k = json.load(f)
    other = sorted(b for b in k["bundles"].keys() | bundles.keys() if k["bundles"].get(b) != bundles.get(b))
    if other:
        sys.exit("%s: this .obb is from another version of the remaster than the one known here (%s). %s" % (
            title, ", ".join("%s %s" % (b, bundles.get(b, "missing")) for b in other), REPORT))
    # Size, format and contents are all part of a texture's file name.
    look = k["looks"][""]
    other = sorted(originals.keys() - look.get("places", look).keys())
    if other:
        sys.exit("%s: this disc has %d textures that are not known here (%s). %s" % (title, len(other), ", ".join(other[:5]), REPORT))
    return k


def make(originals, out, area, review, found, painted, pool, tell, places=None):
    """`places`: the known ones, or None to search. Returns them."""

    def work(item):
        file, t = item
        if t["name"].startswith(area["skip"]):
            return file, t, None, "water, shadow or no good counterpart", None
        picture = disc.picture(t)
        if picture is None:
            return file, t, None, "unsupported format", None
        where = choose(t, picture, area, found, painted) if places is None else places[file]
        if isinstance(where, str):
            return file, t, picture, where, None
        where = (where[0], *crop.fit(picture, *where)) if places is None else (found[where[0]], *where[1:])
        soft = t["format"] != disc.CMPR
        return file, t, picture, where, crop.levels(
            crop.cut(picture, soft, *where, paint=painted.get(where[0].name)), soft)
    print("%s %d textures..." % ("Matching" if places is None else "Cutting out", len(originals)), flush=True)
    results = []
    for r in pool.map(work, originals.items()):
        results.append(r)
        tell(len(results) / len(originals))
    learned = {file: where if isinstance(where, str) else [where[0].name, *where[1:]] for file, _, _, where, _ in results}
    for names, like in area["tint"] if painted else ():
        pairs = np.concatenate([np.zeros((0, 6))] + [
            crop.lesson(old, steps[0]) for _, t, old, where, steps in results
            if steps and where != "recoloured" and where[0].name in painted and t["name"].startswith(like)])
        for i, (file, t, old, reason, steps) in enumerate(results):
            # What the remaster has but did not repaint is meant to stay as it is.
            if reason == "no match found" and old is not None and t["name"].startswith(names) and len(pairs) > 50:
                results[i] = file, t, old, "recoloured", crop.levels(crop.tint(old, pairs), t["format"] != disc.CMPR)
    done = [r for r in results if r[4]]
    if not done:
        sys.exit("None of the textures could be matched. Is this the Android remaster's .obb and a PAL disc?")
    os.makedirs(out, exist_ok=True)
    for old in os.listdir(out):
        if old.startswith("tex1_") and old.endswith(".dds"):
            os.remove(os.path.join(out, old))
    for file, _, _, _, steps in done:
        with open(os.path.join(out, file + ".dds"), "wb") as f:
            f.write(crop.dds(steps))
    if review:
        review_pictures(review, done)
    print("%s: %d of %d textures replaced." % (area["title"], len(done), len(results)))
    recoloured = sum(r[3] == "recoloured" for r in done)
    if recoloured:
        print("  %3d of them are the disc's own, recoloured: the remaster has no such picture." % recoloured)
    for reason in sorted({r[3] for r in results if not r[4]}):
        names = sorted(r[1]["name"] for r in results if r[3] == reason)
        print("  %3d left as they are, %s: %s" % (len(names), reason, ", ".join(names) if len(names) < 50 else names[0] + "..."))
    print("Pack written to %s" % out)
    return learned


def make_own(archive, name, area, a, tell):
    old = area["own"].originals(a.disc)
    bundles = contents(archive, area)
    print("%s: %d textures..." % (area["title"], len(old)), flush=True)
    if a.learn:
        looks = {}
        if name not in stale():                         # made for another version of the game: only what is new is searched for
            with open(os.path.join(KNOWN, name + ".json"), encoding="utf8") as f:
                k = json.load(f)
            looks = k["looks"] if k["bundles"] == bundles else {}
        have = looks.get("", {})
        found = area["own"].learn(archive, {f: t for f, t in old.items() if f not in have}, tell)
        looks = {look: {**looks.get(look, {}), **found.get(look, {})} for look in {**looks, **found}}
        save(name, area, bundles, looks)
    else:
        looks = known(name, area["title"], bundles, old)["looks"]
    if a.no_seasons:
        looks = {"": looks[""]}
    for look, count in area["own"].make(archive, old, looks, os.path.join(a.user, "texture_replacements"), a.threads, tell).items():
        print("%s%s: %d textures replaced." % (area["title"], ", return visits" if look else "", count))


def save(name, area, bundles, looks):
    os.makedirs(KNOWN, exist_ok=True)
    text = json.dumps({"rules": rules(area), "bundles": bundles, "looks": looks}, separators=(",", ":"))
    with open(os.path.join(KNOWN, name + ".json"), "w", encoding="utf8", newline="\n") as f:
        f.write(re.sub(r',(?="tex1_)', ",\n", text) + "\n")


def review_pictures(folder, done):
    """Original and replacement side by side, on green where see-through, to check the matches by eye."""
    from PIL import Image, ImageDraw
    os.makedirs(folder, exist_ok=True)
    for page in range(0, len(done), 24):
        image = Image.new("RGB", (6 * 330, 4 * 180))
        for i, (_, t, old, where, steps) in enumerate(done[page:page + 24]):
            at = (i % 6 * 330, i // 6 * 180)
            for j, x in enumerate((old, steps[0])):
                x = Image.fromarray(x).resize((160, 160), Image.BICUBIC)
                back = Image.new("RGBA", x.size, (0, 160, 0, 255))
                back.alpha_composite(x)
                image.paste(back.convert("RGB"), (at[0] + j * 162, at[1]))
            ImageDraw.Draw(image).text((at[0], at[1] + 163), "%s %dx%d > %dx%d" % (
                t["name"], t["width"], t["height"], steps[0].shape[1], steps[0].shape[0]), "white")
        image.save(os.path.join(folder, "review%d.png" % (page // 24)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("obb")
    p.add_argument("disc")
    p.add_argument("user")
    p.add_argument("--area", choices=sorted(AREAS), action="append", help="default: every area")
    p.add_argument("--no-seasons", action="store_true", help="leave out the repainted looks for return visits")
    p.add_argument("--threads", type=int, default=max(1, min(8, (os.cpu_count() or 2) // 2)),
                   help="default: half the processor, so the computer stays usable meanwhile")
    p.add_argument("--progress", action="store_true", help="also print lines with the share that is done: @part <0..1>")
    p.add_argument("--learn", action="store_true", help="search for every texture, and keep the places in remaster/known")
    p.add_argument("--review", metavar="FOLDER", help="also save side-by-side pictures (needs Pillow)")
    a = p.parse_args()
    if a.learn and a.no_seasons:
        p.error("--learn needs the seasons too")
    if not os.path.isfile(a.obb):
        sys.exit("There is no file %s" % a.obb)
    if not os.path.isdir(os.path.join(a.disc, "files", "dvd", "map")):
        sys.exit("%s is not an extracted disc: it has no files/dvd/map folder." % a.disc)
    if not os.path.isdir(a.user):
        sys.exit("There is no folder %s. Start the game once so that it makes one." % a.user)
    try:
        with zipfile.ZipFile(a.obb) as archive, ThreadPoolExecutor(max(1, a.threads)) as pool:
            inside = set(archive.namelist())
            names = a.area or sorted(AREAS)
            for at, name in enumerate(names):
                area = AREAS[name]
                if "own" in area or "models" in area:
                    def tell(share):
                        if a.progress:
                            print("@part %.4f" % ((at + share) / len(names)), flush=True)
                if "models" in area:
                    if not a.learn:
                        print("%s..." % area["title"], flush=True)
                        print("%s: %d characters made." % (area["title"], area["models"].make(a.obb, a.disc, a.user, a.threads, tell)))
                    continue
                if "own" in area:
                    make_own(archive, name, area, a, tell)
                    continue
                if not all("assets/Android/" + b in inside for b in area["bundles"]):
                    sys.exit("%s does not hold the remaster's %s. It should be the large .obb file of the Android "
                             "version (its name starts with \"main.\")." % (a.obb, area["title"]))
                looks = ("",) if a.no_seasons or not area["season"] else ("", "variants")

                def part(first, size):
                    def tell(share):
                        if a.progress:
                            print("@part %.4f" % ((at + first + size * share) / len(names)), flush=True)
                    return tell
                originals = {}
                for m in area["maps"]:
                    for t in disc.textures(a.disc, m):
                        originals.setdefault(disc.file_name(t), t)
                bundles = contents(archive, area)
                old = None if a.learn else known(name, area["title"], bundles, originals)
                print("%s: reading the remaster's pictures..." % area["title"], flush=True)
                first = .5 if old else .2               # the share of the work that is reading
                if old:
                    needed = {w[0] for look in looks for f, w in old["looks"][look]["places"].items() if f in originals and not isinstance(w, str)}
                    found = sheets(archive, area["bundles"], pool, False, part(0, first), needed)
                else:
                    found = sheets(archive, area["bundles"], pool, tell=part(0, first))
                new = {}
                for i, look in enumerate(looks):
                    print("%s%s" % (area["title"], ", return visits" if look else ""))
                    if look and old:
                        pairs = {s: o for s, o in old["looks"][look]["painted"].items() if s in found}
                        other = sheets(archive, season_bundles(archive, area), pool, False, only=set(pairs.values()))
                        painted = {s: other[o] for s, o in pairs.items()}
                    else:
                        painted = seasons(archive, area, found, pool) if look else {}
                    places = make(originals, os.path.join(a.user, "texture_replacements", look, name), area,
                                  a.review and os.path.join(a.review, look, name), found, painted, pool,
                                  part(first + (1 - first) * i / len(looks), (1 - first) / len(looks)),
                                  old and old["looks"][look]["places"])
                    new[look] = {"painted": {s: o.name for s, o in painted.items()}, "places": places}
                if a.learn:
                    save(name, area, bundles, new)
    except (zipfile.BadZipFile, zipfile.LargeZipFile):
        sys.exit("%s is not a usable .obb file: it is damaged, incomplete or something else." % a.obb)
    except unity.BadBundle as e:
        sys.exit("The pictures in %s could not be read (%s). It may be from another version of the remaster." % (a.obb, e))
    except FileNotFoundError as e:
        sys.exit("The disc folder is missing %s" % e)


if __name__ == "__main__":
    main()
