"""py evidence.py <run>: puts together what an independent look at a finished run needs, in <run>/evidence.

  sheets/NN.png    the pictures, twelve moments to a sheet; every row is one moment on all PCs next to each other
  moments.txt      number, time and what happened there; the full picture is <pc>/<number>-<pc>.png in this folder
  events.jsonl     everything that happened, without the alarms: whoever looks at this shall find for themselves what is wrong
  states.txt       what every PC knew at the moment of every picture, a line for each PC: their lines have to agree
  states.jsonl     the same with everything in it: what a creature does, things on the ground, a friend's motion
  game-<pc>.log    the lines of the game's log about the caravan, and errors, each once with how often it came
  bots.txt         what the bots wanted
  legend.txt       what the numbers mean, and what the game does by itself so that nobody has to guess
"""
import collections, json, os, re, shutil, sys

import games

LEGEND = """Time: seconds of the run's clock in every file; the game runs `speed` times faster (run.json). frame: that PC's own count, 25 for
a second of the game; the PCs' counts differ. A picture shows about 2 to 8 frames after the line of its state.
state of a player or creature: 0 free, 1 strikes, 2 magic or a focus ring, 3 hurt, 9 fallen, 100 and more a special
attack of a boss. frame/sub inside of an object: how long it has been in that state.
near in events: [number, state, distance]. sta: [state, frames left]: 0 frozen, 1 burning, 2 stone, 4 shocked, 7 haste, 8 slow, 9 stopped,
10 on the ground through Gravity, 28 open through Holy.
carries: kind * 1000 + number: 10000 the chalice, 12xxx a key, 33xxx a thing. miasma 1 or 2: it hurts now.
base: the creature's line in the game's table (name in events), kind: its model. weak: 0 all of it, 1 only from strong spells, 2 hurt but
never frozen and so on, 3 nothing. Undead and flying creatures take 1 from anything until Holy or Gravity.
monsters open 0: nothing can hit it now; chief: the boss; branch: its form. "boss state", "stage", "element" in events: the
level's own state (gates, plates, spheres), and the element in the chalice; every level uses these numbers in its own way.
What a guest strikes shows at once on its own PC; the host's word follows, so a creature's health can go back for a moment.
led elsewhere (moogle.away): another PC moves the moogle. Creatures far from everybody do not move.
"""


def main():
    run = games.RUNS / sys.argv[1]
    out = run / "evidence"
    (out / "sheets").mkdir(parents=True, exist_ok=True)
    rows = lambda name: [json.loads(x) for x in open(run / name) if x.strip().endswith("}")]
    with open(out / "events.jsonl", "w") as f:
        for e in rows("events.jsonl"):
            if e["what"] not in ("alarm",):
                f.write(json.dumps(e) + "\n")
    shots = rows("shots.jsonl")
    with open(out / "moments.txt", "w") as f:
        for s in shots:
            why = [w for w in s["why"] if "alarm" not in w]
            f.write("%04d  %6.1fs  %s  %s\n" % (s["shot"], s["t"], " ".join("%s:%s/%s hp%s" % (pc, p["scene"], p["frame"], p["hp"]) for pc, p in s["pcs"].items()), " | ".join(why) or "time"))
    (out / "states.jsonl").write_text((run / "states.jsonl").read_text())
    with open(out / "states.txt", "w") as f:
        for s in rows("states.jsonl"):
            f.write("\n".join(short(s)) + "\n\n")
    pcs = [d.name for d in sorted(run.iterdir()) if d.is_dir() and len(d.name) == 1]
    odd = re.compile(r"error|exception|violation|fail|assert|stall|missing|unknown|invalid|lost|stops|wrong", re.I)
    for pc in pcs:
        lines = collections.OrderedDict()
        for line in open(run / pc / "game.log", encoding="utf-8", errors="replace"):
            line = line.rstrip()
            if "online:" in line or "share:" in line or "the moogle is far" in line or odd.search(line):
                key = re.sub(r"\d+", "#", line)
                first, n, last = lines.get(key, (line, 0, line))
                lines[key] = (first, n + 1, line)
        (out / ("game-%s.log" % pc)).write_text("\n".join(a if n == 1 else "%s   [x%d, last: %s]" % (a, n, b) for a, n, b in lines.values()), encoding="utf-8")
    with open(out / "bots.txt", "w") as f:
        for pc in pcs:
            for line in open(run / pc / "bot.jsonl"):
                try:
                    r = json.loads(line)
                except ValueError:
                    continue
                f.write("%s %6.1fs %6d %s %s\n" % (pc, r["t"], r["frame"], r["what"], json.dumps({k: v for k, v in r.items() if k not in ("t", "frame", "what", "trail", "yaw", "pressed")})[:220]))
    (out / "legend.txt").write_text(LEGEND)
    sheets(run, out, shots, pcs)
    by_hand(run, out, pcs)
    for pc in pcs:                                           # in here, so that nobody has to open the run's own folder, where the alarms are
        (out / pc).mkdir(exist_ok=True)
        for f in [*(run / pc).glob("[0-9]*.png"), *(run / pc).glob("hand-*.png")]:
            if not (out / pc / f.name).exists():
                try:
                    os.link(f, out / pc / f.name)
                except OSError:
                    shutil.copy2(f, out / pc / f.name)
    said = json.loads((run / "run.json").read_text())
    (out / "run.json").write_text(json.dumps(said, indent=1))
    print(out)


def short(row):
    """A line for every PC."""
    at = lambda p: "%d,%d,%d" % tuple(round(v) for v in p)
    for pc, s in sorted(row["pcs"].items()):
        if not s:
            continue
        c = s["caravan"]
        text = "%04d %6.1fs %s frame %d %s/%d %s%s" % (row["shot"], row["t"], pc, s["frame"], s["scene"], s["map"], "HOST" if c["host"] else "guest" if c["joined"] else "alone", "" if s["shown"] & 1 else " story")
        if s["scene"] == "world" and s.get("journey"):
            j = s["journey"]
            text += " | map place %s year %s drops %s won %s element %s" % (j.get("node"), j.get("year"), j.get("drops"), sum(map(bool, j.get("won", ()))), s.get("element"))
        if s["menu"]["page"] and not s["online"]:
            text += " menu page %d" % s["menu"]["page"]
        for m in s.get("me", ()):
            text += " | me %s hp %d/%d state %d carries %s command %s gil %s bag %d" % (at(m["at"]), m["hp"], m["full"], m["state"], m["carries"], m["command"], m["gil"], len(m["bag"]))
        for f in s.get("friends", ()):
            text += " | sees %s%s %s hp %d/%d state %s carries %s" % (f["name"], "(host)" if f["host"] else "", at(f["at"]), f["hp"], f["full"], f.get("state"), f.get("carries", 0))
        if s.get("chalice"):
            text += " | chalice %s circle %d" % (at(s["chalice"]["at"]), s["circle"])
        if s.get("moogle"):
            text += " | moogle %s carries %s led elsewhere %s waits %s" % (at(s["moogle"]["at"]), s["moogle"]["carries"], s["moogle"]["away"], s["moogle"]["stays"])
        text += " | monsters " + (" ".join("%d:%d/%d@%d,%d" % (m["n"], m["hp"], m["full"], m["at"][0], m["at"][2]) for m in s.get("monsters", ()) if m["hp"] > 0) or "none")
        text += " | gates %s chests %s" % ("".join("01"[bool(l["open"])] for l in sorted(s.get("locks", ()), key=lambda l: l["n"])), sum(x["open"] for x in s.get("chests", ())))
        if s.get("rules"):
            text += " | options %s" % json.dumps(s["rules"])
        if s.get("windows"):
            text += " | windows %d" % len(s["windows"])
        yield text


def by_hand(run, out, pcs):
    """What was done with drive.py while the bot was off: sheets/hand-NN.png"""
    from PIL import Image, ImageDraw
    all_of = sorted((f for pc in pcs for f in (run / pc).glob("hand-*.png")), key=lambda f: f.stat().st_mtime)
    for n in range(0, len(all_of), 12):
        sheet = Image.new("RGB", (4 * 320, 3 * 238))
        draw = ImageDraw.Draw(sheet)
        for i, f in enumerate(all_of[n:n + 12]):
            x, y = i % 4 * 320, i // 4 * 238
            draw.text((x + 3, y + 1), "%s %s" % (f.parent.name, f.stem), fill=(255, 230, 120))
            sheet.paste(Image.open(f).convert("RGB").resize((320, 224)), (x, y + 14))
        sheet.save(out / "sheets" / ("hand-%02d.png" % (n // 12 + 1)))


def sheets(run, out, shots, pcs):
    from PIL import Image, ImageDraw
    w, h = 320, 224
    across = max(1, 4 // len(pcs))                           # moments next to each other
    down = 12 // across if len(pcs) < 3 else 5
    per = across * down
    for n in range(0, len(shots), per):
        part = shots[n:n + per]
        sheet = Image.new("RGB", (w * len(pcs) * across + 6 * (across - 1), (h + 14) * ((len(part) + across - 1) // across)))
        draw = ImageDraw.Draw(sheet)
        for i, s in enumerate(part):
            x, y = (i % across) * (w * len(pcs) + 6), (i // across) * (h + 14)
            draw.text((x + 3, y + 1), "%04d  %.1fs  %s" % (s["shot"], s["t"], (" | ".join(v for v in s["why"] if "alarm" not in v) or "time")[:100 * len(pcs) // 2]), fill=(255, 230, 120))
            for j, pc in enumerate(pcs):
                f = run / pc / ("%04d-%s.png" % (s["shot"], pc))
                if f.exists():
                    try:
                        sheet.paste(Image.open(f).convert("RGB").resize((w, h)), (x + j * w, y + 14))
                        continue
                    except OSError:
                        pass
                draw.rectangle((x + j * w, y + 14, x + j * w + w - 1, y + 13 + h), fill=(60, 60, 90))
                draw.text((x + j * w + 90, y + 110), "%s: no picture was taken" % pc, fill=(255, 255, 255))
        sheet.save(out / "sheets" / ("%02d.png" % (n // per + 1)))


if __name__ == "__main__":
    main()
