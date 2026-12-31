"""Watches all games of a run at once: writes down what happens, takes pictures on every PC at the same moment, and says
when something looks wrong. It never plays.

events.jsonl   one line per thing that happened: t (seconds), pc, frame, what, and its details
shots.jsonl    one line per picture: which events caused it
states.jsonl   with every picture everything that each PC knew at that moment
alarms.jsonl   what looks wrong; every alarm comes with pictures of all PCs and the last keys of the player
"""
import json, re, time

import games
from land import gap

# picture when this happens, but not more often than every so many seconds
SHOTS = dict(scene=0, level=0, down=0, up=2, boss=4, prizes=1, gate=1, host=0, joined=0, left=0, saved=0, commands=0, idle=8, cast=12, cured=5, chest=4, menu=6, options=0, window=15, story=4, hurt=12, killed=10, chalice=8, stage=2, element=0, **{"left behind": 6, "boss state": 0, "bot level": 5, "bot map": 0, "bot joint": 2}, notice=0, alarm=0, probe=0, bots=0, reached=0, gear=0)
EVERY = 25                                      # and one in any case after so many seconds of the game
BAD = re.compile(rb"AccessViolation|fatal|FATAL|assert|Traceback|DMA CHECK|bad_alloc|not implemented|stalled|Exception", re.I)
FINE = re.compile(rb"FAIL_FAST|ExceptionInit|cbForceBackground")


HANDS = ("stands still", "no progress", "no progress on the map", "the bot does nothing", "nobody helps", "the host does not lead the moogle")


class Watch:
    def __init__(self, run, links, playing, speed, rate=25):
        self.run, self.links, self.playing, self.speed, self.rate = run, links, playing, speed, rate
        self.began = time.monotonic()
        self.files = {n: open(run / (n + ".jsonl"), "a", buffering=1) for n in ("events", "shots", "states", "alarms")}
        self.last, self.shot_at, self.wanted, self.n, self.queue = {}, {}, [], 0, []
        self.idle, self.again, self.chiefs = {}, {}, {}      # hands in the lap; how often a level began anew; a boss's health at first and at the lowest
        self.left = {}                                       # who said last that the chalice stays behind, and where it was
        self.since, self.raised, self.tail, self.pace, self.totals = {}, {}, {}, {}, {}
        self.any_shot = self.taken = 0
        self.off = set()                                     # PCs whose bot is switched off
        self.soon, self.names, self.turns = [], {}, {}

    def now(self):
        return round(time.monotonic() - self.began, 2)

    def event(self, pc, what, **more):
        s = self.links[pc].s if pc in self.links else {}
        row = dict(t=self.now(), pc=pc, frame=s.get("frame", 0), what=what, **more)
        self.files["events"].write(json.dumps(row) + "\n")
        self.totals[what] = self.totals.get(what, 0) + 1
        every = SHOTS.get(what)
        if every is not None and self.now() - self.shot_at.get(what, -99) >= every / self.speed:
            self.shot_at[what] = self.now()
            self.wanted.append("%s: %s %s" % (pc, what, " ".join("%s=%s" % kv for kv in more.items())[:90]))
        return row

    def alarm(self, pc, what, again=45, **more):
        """Something looks wrong. The same thing is not told again for a while."""
        if pc in self.off and what in HANDS:
            return                                           # somebody plays by hand and may take their time
        key = (pc, what)
        if self.now() - self.raised.get(key, -999) < again:
            return
        self.raised[key] = self.now()
        k = self.links.get(pc)
        row = self.event(pc, "alarm", alarm=what, **more)
        row["keys"] = [(f, b) for f, b in (k.pressed[-12:] if k else [])]
        row["shot"] = self.n + 1
        self.files["alarms"].write(json.dumps(row) + "\n")
        print("%7.1f  ALARM %s %s %s" % (row["t"], pc, what, more), flush=True)

    def lasting(self, key, wrong, frames, seconds=None):
        """True once `wrong` has held for so many frames of the game."""
        now = self.now()
        if not wrong:
            self.since.pop(key, None)
            return False
        return now - self.since.setdefault(key, now) > (seconds or frames / self.rate / self.speed)

    def bots(self):
        """What the bots themselves found out."""
        for pc in self.links:
            f = self.run / pc / "bot.jsonl"
            if not f.exists():
                continue
            with open(f, "rb") as h:
                h.seek(self.tail.get(("bot", pc), 0))
                data = h.read()
            data = data[:data.rfind(b"\n") + 1]
            self.tail["bot", pc] = self.tail.get(("bot", pc), 0) + len(data)
            for line in data.splitlines():
                r = json.loads(line)
                if r["what"] == "probe":
                    self.event(pc, "probe", **{k: v for k, v in r.items() if k not in ("t", "frame", "what")})
                    if not r["ok"]:
                        self.alarm(pc, "not as it should be: " + r["name"], **{k: v for k, v in r.items() if k in ("role", "before", "after")})
                elif r["what"] == "chalice left behind":
                    s = self.links[pc].s                     # between two players who are far from each other he is right to wait
                    split = [f["name"] for f in s.get("friends", ()) if f["hp"] > 0 and gap(f["at"], r["at"]) > 1.2 * s.get("circle", 66)]
                    self.event(pc, "left behind", moogle=r.get("moogle"), at=[round(v) for v in r["at"]], split=split)
                    at = (r.get("moogle") or r.get("chalice") or {}).get("at", (0, 0, 0))
                    was, self.left[pc] = self.left.get(pc), (r["t"], at)
                    all_of = [f["at"] for f in s.get("friends", ()) if f["hp"] > 0] + [r["at"]]
                    middle = [sum(q[i] for q in all_of) / len(all_of) for i in (0, 1, 2)]
                    if len(all_of) > 1 and gap(middle, at) < 16:
                        split = split or ["he stands in their middle"]
                    if not split and was and r["t"] - was[0] < 8 and gap(was[1], at) < 12:       # said twice, and still in the same place: he is not just slow, or in the middle of the group
                        self.alarm(pc, "the moogle does not come after us" if r.get("moogle") else "the carrier does not come after us", moogle=r.get("moogle"), at=r["at"])
                elif r["what"] == "idle":
                    n, last = self.idle.get(pc, (0, 0))
                    n = n + 1 if r["frame"] - last < 460 else 1
                    self.idle[pc] = n, r["frame"]
                    self.event(pc, "idle", thought=r.get("thought", [])[-6:])
                    if n >= 3:
                        self.alarm(pc, "the bot does nothing", thought=r.get("thought", [])[-6:])
                elif r["what"] in ("gear", "commands", "saves", "saved", "could not save", "ring"):
                    self.event(pc, r["what"], **{k: v for k, v in r.items() if k not in ("t", "frame", "what")})
                    if r["what"] == "could not save":
                        self.alarm(pc, "could not save")
                elif r["what"] in ("cannot reach", "stuck", "gives up", "joint", "smash", "level", "boss", "map"):
                    self.event(pc, "bot " + r["what"], **{k: v for k, v in r.items() if k not in ("t", "frame", "what")})

    def look(self):
        """Call this often."""
        if not self.names:
            self.names = next(({f["kind"]: f["name"] for f in b.get("foes", ())} for k in self.links.values() if (b := k.book())), {})
        seen = {pc: k.read() for pc, k in self.links.items() if self.playing[pc]()}
        for pc, k in self.links.items():
            if pc not in seen:
                if self.since.pop(("runs", pc), None):
                    self.alarm(pc, "game gone", code="see the end of game.log")
                continue
            self.since["runs", pc] = 1
            s = seen[pc]
            if s:
                old = self.last.get(pc)
                if old and old["frame"] != s["frame"]:
                    self.compare(pc, old, s)
                    self.check(pc, s)
                self.last[pc] = s
            if self.lasting(("frozen", pc), time.monotonic() - k.seen_at > (8 if pc in self.last and self.last[pc]["frame"] > 100 else 60), 0, 4):
                self.alarm(pc, "frozen", seconds=round(time.monotonic() - k.seen_at), again=300)
        if len(seen) > 1:
            self.together(seen)
        self.logs()
        self.pictures(seen)

    # ---- what happened
    def compare(self, pc, a, b):
        e = lambda what, **more: self.event(pc, what, **more)
        if a["scene"] != b["scene"]:
            e("scene", scene=b["scene"], before=a["scene"])
            if b["scene"] == "ffcc_2":                       # everybody has fallen, and the level begins anew
                n = self.again[pc, a["scene"]] = self.again.get((pc, a["scene"]), 0) + 1
                if n % 3 == 0:
                    self.alarm(pc, "falls again and again", scene=a["scene"], times=n, again=5)
        elif a["map"] != b["map"]:
            e("level", map=b["map"])
        if a["shown"] & 1 != b["shown"] & 1:
            e("story", begins=not b["shown"] & 1)
            if b["shown"] & 1:
                self.soon = [self.now() + d for d in (0.7, 1.6)]    # how people find their places
        if a["menu"]["page"] != b["menu"]["page"]:
            e("menu", page=b["menu"]["page"])
        if a["options"]["open"] != b["options"]["open"]:
            e("options", open=b["options"]["open"], rows=b["options"]["rows"])
        if a.get("rules") != b.get("rules") and "rules" in a and "rules" in b:
            e("options", rules=b["rules"])
        if len(a["windows"]) < len(b["windows"]):
            e("window", windows=len(b["windows"]))
        if a["prizes"] != b["prizes"]:
            e("prizes", open=b["prizes"])
        ca, cb = a["caravan"], b["caravan"]
        for x in ("connected", "joined"):
            if ca[x] != cb[x]:
                e(x if cb[x] else "left", was=x, trouble=cb["trouble"])
        if ca["areaHost"] != cb["areaHost"] or ca["host"] != cb["host"]:
            e("host", me=cb["host"], area=cb["areaHost"])
        if {m["name"]: (m["online"], m["out"]) for m in ca["members"]} != {m["name"]: (m["online"], m["out"]) for m in cb["members"]}:
            e("joined", members=[(m["name"], m["online"], m["out"], m["head"]) for m in cb["members"]])
        if not a.get("me") or not b.get("me") or a["scene"] != b["scene"]:
            return
        p, q = a["me"][0], b["me"][0]
        near = lambda: [(m["n"], m["state"], round(gap(m["at"], q["at"]))) for m in b["monsters"] if m["hp"] > 0 and gap(m["at"], q["at"]) < 60]
        if q["hp"] != p["hp"]:
            e("down" if q["hp"] <= 0 else "up" if p["hp"] <= 0 else "hurt" if q["hp"] < p["hp"] else "cured", hp=q["hp"], before=p["hp"], at=[round(v) for v in q["at"]], miasma=q["miasma"], near=near())
        if q["state"] == 2 and q["charged"] and not p["charged"]:
            e("cast", spell=q["spell"])
        if q["carries"] != p["carries"]:
            e("chalice" if 10 in (q["carries"] // 1000, p["carries"] // 1000) else "carries", now=q["carries"], before=p["carries"])
        if sorted(q["bag"]) != sorted(p["bag"]):
            e("bag", items=len(q["bag"]), more=len(q["bag"]) - len(p["bag"]))
        if q["gil"] != p["gil"]:
            e("gil", gil=q["gil"], more=q["gil"] - p["gil"])
        if [x for x, _ in q["sta"]] != [x for x, _ in p["sta"]]:
            e("status", now=q["sta"])
        ma, mb = {m["n"]: m for m in a["monsters"]}, {m["n"]: m for m in b["monsters"]}
        for n, m in mb.items():
            o = ma.get(n)
            if o and m["hp"] != o["hp"]:
                e("killed" if m["hp"] <= 0 else "wound" if m["hp"] < o["hp"] else "healed", foe=n, name=self.names.get(m["base"], m["base"]), hp=m["hp"], before=o["hp"], left=sum(x["hp"] > 0 for x in mb.values()))
            if o and m.get("chief") and o["hp"] > 0:         # the boss: another form, a big attack, now it can (not) be hurt
                if m.get("branch") != o.get("branch"):
                    e("boss", name=self.names.get(m["base"]), form=m["branch"], before=o["branch"], hp=m["hp"])
                if m["state"] >= 100 and o["state"] != m["state"]:
                    e("boss", name=self.names.get(m["base"]), special=m["state"], hp=m["hp"], at=[round(v) for v in m["at"]])
                if m.get("open") != o.get("open"):
                    self.event(pc, "boss open" if m["open"] else "boss shut", name=self.names.get(m["base"]), hp=m["hp"], state=m["state"])
        if a.get("boss") != b.get("boss") and "boss" in a and "boss" in b:
            e("boss state", now=b["boss"], before=a["boss"])
        for i, (x, y) in enumerate(zip(a.get("stage", ()), b.get("stage", ()))):
            if x != y and self.turns.get((pc, b["scene"], i), 0) < 12:     # plates, spheres, plants, holes; some count like a clock
                self.turns[pc, b["scene"], i] = self.turns.get((pc, b["scene"], i), 0) + 1
                e("stage", part=i, now=y, before=x)
        if a.get("element") != b.get("element") and "element" in a and "element" in b:
            e("element", now=b["element"], before=a["element"])
        oa, ob = {l["n"]: l["open"] for l in a["locks"]}, {l["n"]: l["open"] for l in b["locks"]}
        for n, o in ob.items():
            if n in oa and oa[n] != o:
                e("gate", n=n, open=o)
        if sum(c["open"] for c in a["chests"]) < sum(c["open"] for c in b["chests"]) and len(a["chests"]) == len(b["chests"]):
            e("chest", open=sum(c["open"] for c in b["chests"]), of=len(b["chests"]))
        fa, fb = {(f["id"], f["slot"]): f for f in a["friends"]}, {(f["id"], f["slot"]): f for f in b["friends"]}
        for x in fb.keys() - fa.keys():
            e("friend", name=fb[x]["name"], here=1)
        for x in fa.keys() - fb.keys():
            e("friend", name=fa[x]["name"], here=0)

    # ---- what looks wrong on one PC
    def check(self, pc, s):
        t, f = self.pace.get(pc, (0, 0))
        if self.now() - t >= 5:
            if t and s["frame"] > f:
                got = (s["frame"] - f) / (self.now() - t)
                self.event(pc, "pace", fps=round(got, 1), of=self.rate * self.speed)
                if self.lasting(("slow", pc), got < 0.5 * self.rate * self.speed, 0, 11) :
                    self.alarm(pc, "slow", fps=round(got, 1), of=self.rate * self.speed, again=120)
            self.pace[pc] = (self.now(), s["frame"])
        if s["scene"] == "world" and s["online"] and s.get("journey"):
            j = s["journey"]
            sign = (j.get("node"), round(j.get("x", 0)), round(j.get("z", 0)), s["caravan"].get("stored"), str(s.get("page")), len(s["windows"]))
            if sign != self.last.get(("map", pc)):
                self.last["map", pc] = sign
                self.since.pop(("map", pc), None)
            if self.lasting(("map", pc), True, 60 * self.rate):
                self.alarm(pc, "no progress on the map", node=j.get("node"), page=s.get("page"))
        else:
            self.since.pop(("map", pc), None)
        for m in s.get("monsters", ()):
            if m.get("chief") and m["full"]:
                name = self.names.get(m["base"], str(m["base"]))
                most, least = self.chiefs.get(name, (m["full"], m["hp"]))
                self.chiefs[name] = max(most, m["full"]), min(least, m["hp"])
        if not s.get("me"):
            self.since.pop(("still", pc), None)
            if s["online"] and s["scene"] not in ("world",) and self.lasting(("nobody", pc, s["scene"]), True, 150 * self.rate):
                self.alarm(pc, "nobody on screen for long", scene=s["scene"])
            return
        me = s["me"][0]
        if me["hp"] > me["full"]:
            self.alarm(pc, "more health than there can be", hp=me["hp"], full=me["full"])
        won = any(t["is"] == "ManaTree" and gap(t["at"], me["at"]) < 300 for t in s.get("things", ()))      # beside the tree, far below the arena
        if not won and (self.lasting(("fell", pc), me["at"][1] < -150 and s["shown"] & 1, 50)):
            self.alarm(pc, "fell out of the level", at=me["at"])
        sign = (s["scene"], s["map"], tuple(round(v / 8) for v in me["at"]), sum(m["hp"] for m in s["monsters"]), len(me["bag"]), me["carries"], me["hp"] > 0)
        if sign != self.last.get(("sign", pc)):
            self.last["sign", pc] = sign
            self.since.pop(("still", pc), None)
        if self.lasting(("still", pc), s["shown"] & 1 and not s["paused"] and me["hp"] > 0, 45 * self.rate):
            self.alarm(pc, "stands still", at=[round(v) for v in me["at"]], hp=me["hp"], state=me["state"], free=me["free"], windows=len(s["windows"]))
        mog = s.get("moogle")
        if self.lasting(("led", pc), bool(mog and mog["away"] and (s.get("rules") or {}).get("moogle") and s["caravan"]["host"] and s.get("friends") and not any(f["carries"] // 1000 == 10 for f in s["friends"])), 5 * self.rate):
            self.alarm(pc, "the host does not lead the moogle", moogle=mog, chalice=s.get("chalice"))
        if self.lasting(("lies", pc), s["shown"] & 1 and me["hp"] <= 0, 60 * self.rate):
            self.alarm(pc, "nobody helps", at=[round(v) for v in me["at"]], friends=[(f["name"], f["hp"], round(gap(f["at"], me["at"]))) for f in s["friends"]])
        done = (s["scene"], s["map"], sum(m["hp"] > 0 for m in s["monsters"]), sum(max(0, m["hp"]) for m in s["monsters"] if m.get("chief")) // 10, sum(l["open"] for l in s["locks"]), sum(c["open"] for c in s["chests"]))
        if done != self.last.get(("done", pc)):
            self.last["done", pc] = done
            self.since.pop(("done", pc), None)
        if self.lasting(("done", pc), True, 200 * self.rate):
            self.alarm(pc, "no progress", scene=s["scene"], left=done[2], again=200)
        c = s.get("chalice")
        if c and not won and self.lasting(("deep", pc), s["shown"] & 1 and me["hp"] > 0 and abs(c["at"][1] - me["at"][1]) > 200, 0, 1.5):
            self.alarm(pc, "the chalice is far above or below us", chalice=c["at"], at=me["at"], moogle=s.get("moogle"))
        if c and self.lasting(("miasma", pc, "hurts"), me["hp"] > 0 and me["miasma"] == 2 and gap(c["at"], me["at"]) < 0.8 * s["circle"], 4 * self.rate, 2):
            self.alarm(pc, "the miasma hurts inside of the circle", chalice=c["at"], at=me["at"])
        if c and self.lasting(("miasma", pc), me["hp"] > 0 and s["shown"] & 1 and not won and gap(c["at"], me["at"]) > 1.15 * s["circle"] > 11, 12 * self.rate):
            self.alarm(pc, "outside of the circle", d=round(gap(c["at"], me["at"])), circle=round(s["circle"]), moogle=s.get("moogle"))

    # ---- do all PCs tell the same story?
    def together(self, seen):
        lead = [pc for pc, s in seen.items() if s and s["online"]]
        ids = {seen[pc]["caravan"]["me"]: pc for pc in lead if seen[pc]["caravan"]["me"]}
        for area in {seen[pc]["caravan"]["area"] for pc in lead if seen[pc]["caravan"]["area"]}:
            here = [pc for pc in lead if seen[pc]["caravan"]["area"] == area]
            hosts = [pc for pc in here if seen[pc]["caravan"]["host"]]
            if self.lasting(("hosts", area), len(here) > 1 and len(hosts) != 1, 0, 6):
                self.alarm(here[0], "%d hosts" % len(hosts), hosts=hosts, here=here)
        on_map = [pc for pc in lead if seen[pc]["scene"] == "world" and seen[pc].get("journey")]
        for pc in on_map[1:]:
            places = [[seen[x]["journey"].get(k) for k in ("node", "year", "drops")] + [seen[x].get("element")] for x in (on_map[0], pc)]
            if self.lasting(("journey", pc), places[0] != places[1], 0, 8):
                self.alarm(pc, "another place, year or element on the map than " + on_map[0], here=places[1], there=places[0])
        for pc in lead:
            s = seen[pc]
            mates = [o for o in lead if o != pc and seen[o]["caravan"]["area"] and seen[o]["caravan"]["area"] == s["caravan"]["area"]]
            if not s.get("me") or not s["shown"] & 1:
                continue
            for o in mates:
                t = seen[o]
                if not t.get("me") or not t["shown"] & 1:
                    continue
                f = next((f for f in s["friends"] if ids.get(f["id"]) == o), None)
                if self.lasting(("missing", pc, o), f is None or not f["stands"], 5 * self.rate, 6):
                    self.alarm(pc, "does not see " + o)
                if f:
                    you = t["me"][0]
                    if self.lasting(("where", pc, o), gap(f["at"], you["at"]) > 45, 3 * self.rate, 3):
                        self.alarm(pc, "sees %s somewhere else" % o, seen=[round(v) for v in f["at"]], really=[round(v) for v in you["at"]])
                    if self.lasting(("hp", pc, o), f["hp"] != you["hp"], 3 * self.rate, 3):
                        self.alarm(pc, "sees other health of " + o, seen=f["hp"], really=you["hp"])
                if o < pc:
                    continue
                ma, mb = {m["n"]: m for m in s["monsters"]}, {m["n"]: m for m in t["monsters"]}
                for n in ma.keys() | mb.keys():
                    x, y = ma.get(n), mb.get(n)
                    ha, hb = x["hp"] if x else 0, y["hp"] if y else 0
                    if self.lasting(("foe", pc, o, n), ha != hb, 3 * self.rate, 3):
                        self.alarm(pc, "other health of a monster than " + o, foe=n, here=ha, there=hb)
                    if x and y and ha > 0 and hb > 0 and self.lasting(("foeat", pc, o, n), gap(x["at"], y["at"]) > 40, 0, 2):
                        self.alarm(pc, "a monster is somewhere else than on " + o, foe=n, here=[round(v) for v in x["at"]], there=[round(v) for v in y["at"]])
                if s.get("chalice") and t.get("chalice") and self.lasting(("cup", pc, o), gap(s["chalice"]["at"], t["chalice"]["at"]) > 30 or abs(s["chalice"]["at"][1] - t["chalice"]["at"][1]) > 60, 0, 0.8):
                    self.alarm(pc, "the chalice is somewhere else than on " + o, here=[round(v) for v in s["chalice"]["at"]], there=[round(v) for v in t["chalice"]["at"]])
                if self.lasting(("gates", pc, o), {l["n"]: l["open"] for l in s["locks"]} != {l["n"]: l["open"] for l in t["locks"]}, 0, 5):
                    self.alarm(pc, "other gates are open than on " + o)
                if self.lasting(("rules", pc, o), s.get("rules") != t.get("rules"), 0, 6):
                    self.alarm(pc, "other options than " + o, here=s.get("rules"), there=t.get("rules"))
            for o in lead:
                if o > pc and self.lasting(("apart", pc, o), seen[o]["scene"] != s["scene"], 90 * self.rate):
                    self.alarm(pc, "in another place than " + o, here=s["scene"], there=seen[o]["scene"], again=120)

    # ---- the games' own logs
    def logs(self):
        now = time.monotonic()
        if now - self.since.get("logs", 0) < 1:
            return
        self.since["logs"] = now
        self.bots()
        for name in [pc + "/game.log" for pc in self.links] + ["server.log"]:
            f = self.run / name
            if not f.exists():
                continue
            with open(f, "rb") as h:
                h.seek(self.tail.get(name, 0))
                data = h.read(4 << 20)
            data = data[:data.rfind(b"\n") + 1]
            self.tail[name] = self.tail.get(name, 0) + len(data)
            for line in data.splitlines():
                if b"the moogle is far from us" in line:
                    self.event(name.split("/")[0], "moogle far", line=line[:300].decode("utf-8", "replace"))
                if BAD.search(line) and not FINE.search(line):
                    self.alarm(name.split("/")[0], "log: " + BAD.search(line).group().decode(), line=line[:300].decode("utf-8", "replace"))

    # ---- pictures
    def pictures(self, seen):
        now = self.now()
        if self.soon and now > self.soon[0]:
            self.soon.pop(0)
            self.wanted.append("just begun")
        if now - self.any_shot > max(6, EVERY / self.speed) and not self.wanted:
            self.wanted.append("time")
        if not self.wanted or now - self.any_shot < 0.6:         # the same moment on all PCs, and time to write it down
            return
        self.any_shot = now
        self.n += 1
        why, self.wanted = self.wanted, []
        self.files["states"].write(json.dumps(dict(shot=self.n, t=now, pcs=seen)) + "\n")
        for pc in seen:
            games.shot(self.run / pc, "%04d-%s" % (self.n, pc))
        self.files["shots"].write(json.dumps(dict(shot=self.n, t=now, why=why[:8], pcs={pc: dict(frame=s.get("frame"), scene=s.get("scene"), hp=[m["hp"] for m in s.get("me", [])]) for pc, s in seen.items() if s})) + "\n")
