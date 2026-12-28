#!/usr/bin/env python3
"""Makes a pack of sharper scenery textures from your own copies of the game.

    python remaster_textures.py <remaster .obb> <disc folder> <game's user folder> [--area river-belle]

The .obb is the large data file of the Android version of FINAL FANTASY CRYSTAL CHRONICLES Remastered Edition; the
disc folder is the extracted GameCube disc the port already uses (it has a "files" folder inside); the user folder is
the one with the port's Config.toml. The pack goes to <user folder>/texture_replacements/<area>, and a level's
look on return visits, in a later year, to texture_replacements/variants/<area>; delete the folders to be rid of them. Textures without a sharper version in the remaster are left out, and the game uses its own for them.

Needs Python 3.9 or later with numpy. Nothing is downloaded, and none of the input files are changed."""
import argparse, os, re, sys, zipfile
from concurrent.futures import ThreadPoolExecutor

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
try:
    import numpy as np
except ImportError:
    sys.exit("This needs numpy. Install it with:  python -m pip install numpy")
from remaster import astc, crop, disc, match, unity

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
LIKE, DETAIL = 0.78, 0.5        # least likeness of the whole picture, and of its fine detail, to count as the same one
SEASONAL = (LIKE, DETAIL), (0.7, 0.39), (0.9, 0.3)      # the same, for a sheet that the season repainted
LARGER = 1.3                    # least gain in area that is worth a replacement


def sheets(archive, bundles, pool, prepare=True):
    found = {}
    for bundle in bundles:
        for name, w, h, fmt, data in unity.textures(archive.read("assets/Android/" + bundle)):
            if fmt in unity.ASTC and min(w, h) >= 64 and not any(k in name for k in ("normal", "nomal", "mask")):
                found.setdefault(name, (w, h, unity.ASTC[fmt], data))

    def load(item):
        name, (w, h, block, data) = item
        sheet = match.Sheet(name, astc.decode(data, w, h, block, block)[::-1])
        if prepare:
            sheet.prepare()
        return name, sheet
    return dict(pool.map(load, found.items()))


def _layout(name):
    """A sheet's name without its stage number: the seasons' sheets differ in nothing else."""
    return re.sub(r"stg\d+", "", name).replace("wall001", "wall01")


def seasons(archive, area, found, pool):
    """{sheet name: the same sheet in the other season}, only for those that were painted anew."""
    names = {n.rsplit("/", 1)[-1] for n in archive.namelist()}
    other = sheets(archive, [b for b in ("stg%03dmap%03d" % (area["season"], m) for m in range(len(area["maps"])))
                             if b in names], pool, prepare=False)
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


def make(archive, root, out, area, review, season):
    originals = {}
    for name in area["maps"]:
        for t in disc.textures(root, name):
            originals.setdefault(disc.file_name(t), t)
    # Half the processor, so the computer stays usable meanwhile.
    with ThreadPoolExecutor(max(1, min(8, (os.cpu_count() or 2) // 2))) as pool:
        print("Reading the remaster's pictures...", flush=True)
        found = sheets(archive, area["bundles"], pool)
        painted = seasons(archive, area, found, pool) if season else {}

        def work(item):
            file, t = item
            if t["name"].startswith(area["skip"]):
                return file, t, None, "water, shadow or no good counterpart", None
            picture = disc.picture(t)
            if picture is None:
                return file, t, None, "unsupported format", None
            where = choose(t, picture, area, found, painted)
            if isinstance(where, str):
                return file, t, picture, where, None
            soft = t["format"] != disc.CMPR
            return file, t, picture, where, crop.levels(
                crop.cut(picture, soft, *where, paint=painted.get(where[0].name)), soft)
        print("Matching %d textures, this takes about a minute..." % len(originals), flush=True)
        results = list(pool.map(work, originals.items()))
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
    p.add_argument("--review", metavar="FOLDER", help="also save side-by-side pictures (needs Pillow)")
    a = p.parse_args()
    if not os.path.isfile(a.obb):
        sys.exit("There is no file %s" % a.obb)
    if not os.path.isdir(os.path.join(a.disc, "files", "dvd", "map")):
        sys.exit("%s is not an extracted disc: it has no files/dvd/map folder." % a.disc)
    if not os.path.isdir(a.user):
        sys.exit("There is no folder %s. Start the game once so that it makes one." % a.user)
    try:
        with zipfile.ZipFile(a.obb) as archive:
            inside = set(archive.namelist())
            for name in a.area or sorted(AREAS):
                area = AREAS[name]
                if not all("assets/Android/" + b in inside for b in area["bundles"]):
                    sys.exit("%s does not hold the remaster's %s. It should be the large .obb file of the Android "
                             "version (its name starts with \"main.\")." % (a.obb, area["title"]))
                for look in ("",) if a.no_seasons or not area["season"] else ("", "variants"):
                    print("%s%s" % (area["title"], ", return visits" if look else ""))
                    make(archive, a.disc, os.path.join(a.user, "texture_replacements", look, name), area,
                         a.review and os.path.join(a.review, look, name), bool(look))
    except (zipfile.BadZipFile, zipfile.LargeZipFile):
        sys.exit("%s is not a usable .obb file: it is damaged, incomplete or something else." % a.obb)
    except unity.BadBundle as e:
        sys.exit("The pictures in %s could not be read (%s). It may be from another version of the remaster." % (a.obb, e))
    except FileNotFoundError as e:
        sys.exit("The disc folder is missing %s" % e)


if __name__ == "__main__":
    main()
