"""The way through each level: which exit leads on, and what opens the way when it is shut. A player who has been here before
knows this; the bot has it out of the game's scripts. It only decides where to walk and what to do there: everything is done
with the buttons, and whatever is not listed here is found by looking around (player.way_on).

ON: the exit that leads to the next part. PLAN: what to do, in this order, as long as no way leads to that exit."""
import math

from land import gap
from link import *

ON = {"river_0": 0, "gob_0": 1, "gob_1": 9, "mine_0": 0, "mine_1": 1, "mine_2": 0, "kinoko_0": 0, "ruin_0": 0, "ruin_1": 0, "lava_0": 0, "lava_1": 3, "fort_0": 0,
      "cave_0": 0, "cave_1": 0, "water_0": 0, "desert_0": 2, "desert_1": 1, "swamp_0": 0, "swamp_1": 1, "swamp_2": 1, "city_0": 0, "city_1": 2, "meteo_0": 0, "meteo_1": 0}

SPHERE = lambda n, at: ("sphere", n, at)                     # one blow or more until it is gone
FIRE = lambda n, at: ("fire", n, at)                         # a plant: gives way to Fire only, and grows again
PLATE = lambda i, bit, at: ("plate", (i, bit), at)           # stand on it until this bit of the level's state is set
PAIR = lambda i, bit, at, two: ("pair", (i, bit), at, two)   # the chalice on one plate, myself on the other
POT = lambda i, bit, pot, hole: ("pot", (i, bit), pot, hole)
PLAN = {
    "gob_0": [SPHERE(24006, (-296, 60, -308))],              # exit 0 leads into a room with two shut gates and a crevice
    "gob_1": [SPHERE(24103, (425, 60, -307)), SPHERE(24104, (520, 60, -281))],
    "mine_0": [("cart", (2, 128)), PLATE(0, 1, (340, 0, -205)), ("cart", (2, 256)), PLATE(1, 1, (480, 0, -1106)), ("cart", (2, 512))],
    "kinoko_0": [("mushroom", (-322, -5, -67))],
    "ruin_1": [FIRE(25100, (-25, 0, 252)), FIRE(25105, (71, 0, 195)), FIRE(25109, (204, 0, 144)), FIRE(25110, (334, 0, 60)), FIRE(25112, (303, 0, -44)), FIRE(25113, (151, 0, -14))],
    "lava_0": [POT(0, 1, (-70, 135, -293), (-53, 135, -314))],
    "lava_1": [POT(0, 8, (24, 0, -689), (-60, 188, -968))],
    "cave_1": [SPHERE(27102, (942, 0, -309))],
    "water_0": [("fountain", (-320, -40, -187), (-434.8, -45, -52.4))],
    "city_0": [PAIR(4, 60, (-1162, -20, -230), (-1282, -20, -230)), PLATE(4, 192, (-686, 20, -391)), PLATE(3, 1, (-771, 100, 60)), ("exit", 2)],
    "meteo_0": [SPHERE(31001, (-162, 296, -576)), SPHERE(31010, (-161, 178, -168)), SPHERE(31008, (-299, 70, 158))],
}
KEYHOLES = {"gob_1": (0,), "mine_1": (0,), "ruin_0": (0,), "ruin_1": (3,), "water_0": (3,), "city_0": (0,)}      # the gates that matter; any key fits any of them
RAILS = [(0, -90), (37, -180), (390, -180), (390, -1032), (425, -1080), (510, -1130), (510, -1386)]
AVOID = {"desert_0": [(-437, -1087), (-738, -1864), (587, -615)], "desert_1": [(-233, -2922)], "fort_1": [(110, 110), (-100, -110)]}
ROOMS = {2: 2, 3: 12, 4: 48, 5: 64, 6: 385, 7: 512}          # the temple of the Gigas: what its rooms' creatures leave behind
HALL = {2: (-175, -312), 3: (-175, -663), 4: (0, -675), 5: (175, -663), 6: (175, -512), 7: (175, -75)}
OUT = {1: ((-420, 518), (-335, 520)), 2: ((-545, -575), (-475, -570)), 3: ((-1015, -800), (-948, -800)), 4: ((0, -1120), (0, -1038)), 5: ((1013, -800), (935, -798)),
       6: ((545, -575), (452, -572)), 7: ((420, 518), (340, 522))}


class Levels:
    def __init__(self, player):
        self.p, self.said, self.seen, self.reach_at = player, None, {}, {}
        self.tried, self.trying = {}, None                   # exits that lead back or round about, how often each was taken
        self.asked = 0
        self.needs = None                                    # what must stay in my hands although nobody asked me to carry it

    def leads_on(self, s, n):
        """Does this exit lead further? (9 is the way back to the map, others lead back or round about.)"""
        on = ON.get(s["scene"])
        if s["scene"] in ("stream_0", "stream_1"):           # to the other bank
            if self.seen.get("bank", (None,))[0] != s["scene"] or s["frame"] < self.seen["bank"][2]:
                self.seen["bank"] = (s["scene"], 1 if self.p.me["at"][2] > 0 else 0, s["frame"])
            return n == self.seen["bank"][1]
        if s["scene"].startswith("gigas_"):
            return False
        return n == on if on is not None else n != 9

    def note(self, what, to):
        if self.said != (self.p.scene, what):
            self.said = (self.p.scene, what)
            self.p.log("level", did=what, to=[round(v) for v in to], at=[round(v) for v in self.p.me["at"]], stage=self.p.s.get("stage"))

    def can(self, to, near=24):
        """Is there a way to that place, or to just beside it? Asked again now and then."""
        now, key = self.p.s["frame"], (self.p.scene, round(to[0]), round(to[-1]))
        old = self.reach_at.get(key)
        if old and now - old[0] < 60:
            return old[1]
        me, land = self.p.me["at"], self.p.land
        level = lambda q: len(to) < 3 or (c := land.near(q)) is not None and abs(land.cells[c[:2]][c[2]][0] - to[1]) < 30      # not the floor below it
        yes = gap(me, to) < near and (len(to) < 3 or abs(me[1] - to[1]) < 30) or level(to) and bool(land.path(me, to)) or any(
            level(q) and land.path(me, q) for a in range(0, 8, 2) if land.near(q := (to[0] + near * math.sin(a * math.pi / 4), to[1] if len(to) > 2 else me[1], to[-1] + near * math.cos(a * math.pi / 4)), 1))
        self.reach_at[key] = (now, yes)
        return yes

    def thing(self, name, number=None, at=None):
        out = [t for t in self.p.s.get("things", ()) if t["is"] == name and (number is None or number in (t["v"][0], t["v"][8]))]
        return min(out, key=lambda t: gap(t["at"], at or self.p.me["at"]), default=None)

    def stage(self, i, bit):
        return self.p.s.get("stage", [0] * 8)[i] & bit == bit

    def open(self, s):
        """The way on is open: nothing more has to be done."""
        on = ON.get(s["scene"])
        e = next((e for e in s["exits"] if e["n"] == on), None)
        return e is not None and self.can(e["at"], 16)

    def step(self, s):
        """The buttons for the next thing on the list that can be done from here; None: nothing to do."""
        self.needs, self.asked = None, s["frame"]
        scene = s["scene"]
        if scene.startswith("gigas_") and scene != "gigas_8":
            return self.gigas(s, int(scene[-1]))
        if scene not in ON or not self.p.land.whole or scene != "mine_0" and self.open(s):      # crates do not show in the picture of the ground
            return None
        for step in PLAN.get(scene, ()):
            pad = getattr(self, "do_" + step[0])(s, *step[1:])
            if pad is not None:
                return pad
        return self.explore(s)

    def explore(self, s):
        """Nothing on the list helps and the way on is shut: what somebody does who is here for the first time. Strike every
        switch that can be reached; then try a way that has not been tried yet, or not so often."""
        for t in s.get("things", ()):
            if t["is"] == "SwitchSphere" and t["v"][11] & 1 and (pad := self.do_sphere(s, t["v"][8], t["at"])) is not None:
                return pad
        if self.p.offered and self.p.offered[1]:
            return None                                      # there are still monsters or chests
        ways = [e for e in s["exits"] if e["n"] not in (ON[s["scene"]], 9) and self.can(e["at"], 16)]
        if not ways:
            return None
        e = min(ways, key=lambda e: self.tried.get((s["scene"], e["n"]), 0))
        if gap(e["at"], self.p.me["at"]) < 30 and self.trying != (s["scene"], e["n"]):
            self.trying = s["scene"], e["n"]
            self.tried[self.trying] = self.tried.get(self.trying, 0) + 1
        return self.go("tries exit %d" % e["n"], e["at"], 2)

    def go(self, what, to, near=6, **more):
        self.note(what, to)
        return self.p.walk(to, near, **more)

    # ---- one thing each
    def do_sphere(self, s, n, at):
        t = self.thing("SwitchSphere", n)
        if not t or t["v"][5] or t["v"][10] <= 0 or not self.can(at, 14):      # one that has been struck is gone
            return None
        me = self.p.me["at"]
        if gap(at, me) > 19:                                 # it is solid itself: nearer than 15 nobody gets
            return self.go("strikes %d" % n, at, 16)
        self.p.begin("strike", self.p.smash(at))
        return 0

    def do_fire(self, s, n, at):
        t = self.thing("SwitchSphere", n)
        i = self.p.slot(519)
        if not t or t["v"][10] <= 0 or i is None or not self.can(at, 40):
            return None
        if gap(at, self.p.me["at"]) > 46:
            return self.go("burns %d" % n, at, 44)
        self.p.begin("burn", self.p.cast(i, lambda: at, None))
        return 0

    def do_plate(self, s, where, at, leash=True):
        if self.stage(*where) or not self.can(at):
            return None
        return self.go("steps on the plate", at, 3) if gap(at, self.p.me["at"]) > 4 else 0

    def do_pair(self, s, where, at, two):
        if self.stage(*where) or not self.can(at) or not s.get("chalice"):
            return None
        c = s["chalice"]["at"]
        if gap(c, at) < 9 and not self.p.me["carries"] and not (s.get("moogle") or {}).get("carries"):
            return self.go("stands on the other plate", two, 3, leash=False) if gap(two, self.p.me["at"]) > 4 else 0
        return self.lay_down(s, at)

    def lay_down(self, s, at):
        """Take the chalice, put it down there; the moogle is told to wait so that he does not fetch it."""
        self.needs = "chalice"
        if self.p.me["carries"] // 1000 != 10:
            return self.fetch(s)
        if gap(at, self.p.me["at"]) > 4:
            return self.go("brings the chalice", at, 3, leash=False)
        self.p.begin("drop", self.p.put_down())
        return 0

    def fetch(self, s):
        """The chalice into my own hands: X tells the moogle to leave it, then it is taken up."""
        m, c, me = s.get("moogle"), s["chalice"]["at"], self.p.me
        if me["carries"]:
            self.p.begin("drop", self.p.put_down())
            return 0
        if m and m["carries"] and not m["stays"]:
            if self.p.away.get("call", 0) > s["frame"]:
                return 0
            self.p.away["call"] = s["frame"] + 60
            self.p.begin("call", self.p.push(X))
            return 0
        if gap(c, me["at"]) > 12:
            return self.go("takes the chalice", c, 8, leash=False)
        self.p.begin("chalice", self.p.take("chalice", c))
        return 0

    def do_mushroom(self, s, at):
        if not self.can(at) or not s.get("chalice"):
            return None
        self.needs = "chalice"
        if self.p.me["carries"] // 1000 != 10:
            return self.fetch(s)
        return self.go("jumps from the mushroom", at, 3, leash=False) if gap(at, self.p.me["at"]) > 5 else 0

    def do_pot(self, s, where, pot, hole):
        if self.stage(*where):
            return None
        self.needs = "pot"
        if self.p.me["carries"] // 1000 == 13:
            if not self.can(hole):
                return None
            if gap(hole, self.p.me["at"]) > 13:
                return self.go("brings the pot", hole, 10)
            self.p.begin("pot", self.p.take("hole", hole))
            return 0
        pots = [i for i in s["items"] if i["kind"] == 13 and not i["held"] and self.can(i["at"])]
        if not pots:
            return self.go("looks for the pot", pot, 10) if self.can(pot) and gap(pot, self.p.me["at"]) > 14 else None
        at = min(pots, key=lambda i: gap(i["at"], hole))["at"]
        if gap(at, self.p.me["at"]) > 11:
            return self.go("fetches the pot", at, 8)
        self.p.begin("pot", self.p.take("pot", at))
        return 0

    def do_fountain(self, s, plate, key):
        """The chalice on the plate lets the water rise; then the key can be reached, outside of the circle."""
        if self.p.me["carries"] // 1000 == 12 or not [l for l in s["locks"] if not l["open"]] or not s.get("chalice"):
            return None
        if gap(s["chalice"]["at"], plate) < 9 and not (s.get("moogle") or {}).get("carries") and not self.p.me["carries"]:
            if gap(key, self.p.me["at"]) > 10:
                return self.go("fetches the key", key, 7, leash=False)
            self.p.begin("key", self.p.take("key", key))
            return 0
        return self.lay_down(s, plate) if self.can(plate) else None

    def do_exit(self, s, n):
        e = next((e for e in s["exits"] if e["n"] == n), None)
        return self.go("goes round by exit %d" % n, e["at"], 2) if e and self.can(e["at"], 16) else None

    def do_cart(self, s, where):
        """From behind, along the rails; one blow sends it a long way."""
        if self.stage(*where):
            return None
        t = self.thing("Truck")
        if not t:
            to = (0, 0, -60)
            return self.go("looks for the cart", to, 20) if self.can(to) else None
        at, was = t["at"], self.seen.get("cart")
        self.seen["cart"] = (at, s["frame"]) if not was or gap(at, was[0]) > 0.5 else was
        if s["frame"] - self.seen["cart"][1] < 15:           # it rolls
            return 0 if gap(at, self.p.me["at"]) < 160 else self.p.walk(at, 40)
        x, z = self.ahead(at)
        d = math.hypot(x - at[0], z - at[2]) or 1
        ux, uz = (x - at[0]) / d, (z - at[2]) / d
        behind, me = [at[0] - ux * 20, at[1], at[2] - uz * 20], self.p.me["at"]
        if not self.can(behind, 12):
            return None
        along = (at[0] - me[0]) * ux + (at[2] - me[2]) * uz
        off = abs((at[0] - me[0]) * uz - (at[2] - me[2]) * ux)
        if along < 8 or along > 26 or off > 5:
            return self.go("pushes the cart", behind, 3)
        self.p.begin("cart", self.p.smash(at, 1))
        return 0

    def ahead(self, at):
        """The next bend of the rails, seen from the cart."""
        best = None
        for a, b in zip(RAILS, RAILS[1:]):
            n = (b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2
            t = max(0, min(1, ((at[0] - a[0]) * (b[0] - a[0]) + (at[2] - a[1]) * (b[1] - a[1])) / n))
            d = math.hypot(a[0] + t * (b[0] - a[0]) - at[0], a[1] + t * (b[1] - a[1]) - at[2])
            if best is None or d < best[0] - 0.5:
                best = (d, b if t < 0.97 else RAILS[min(RAILS.index(b) + 1, len(RAILS) - 1)])
        return best[1]

    def gigas(self, s, room):
        """The hall and its seven rooms: each door has a plate that takes the tribe of its sign; the lord shows himself once
        the right creatures of all rooms are beaten."""
        done = s.get("stage", [0])[0]
        if room == 0:
            left = [r for r, bits in ROOMS.items() if done & bits != bits] or [4]
            to = min(left, key=lambda r: gap(HALL[r], self.p.me["at"]))
            plate = HALL[to]
            beyond = (0, 0, -748) if to == 4 else (math.copysign(262, plate[0]), 0, plate[1])
        else:
            if ROOMS.get(room, 0) & ~done and self.p.foes():
                return None                                  # there is still somebody to beat here
            plate, beyond = OUT[room]
        t = self.thing("raceSw", at=plate)
        plate = (plate[0], self.p.me["at"][1], plate[1])
        if t and t["v"][13] == 2 or self.can(beyond, 8) and gap(beyond, self.p.me["at"]) < 60:
            return self.go("through the door", beyond, 2, leash=False) or self.p.steer(beyond)
        if not self.can(plate):
            return None
        return self.go("waits for the sign", plate, 3) if gap(plate, self.p.me["at"]) > 5 else 0
