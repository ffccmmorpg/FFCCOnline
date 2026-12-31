"""How each boss is fought. What the table of creatures says about them (immune to what, how far they reach) is in foes.py; here
is what somebody learns by losing: when to run, whom to beat first, what has to be done before it can be hurt at all.
Read out of the game's own scripts and engine, for one player as for four; the later years' bosses are in the same places."""
import math

from land import gap

JOINS = ("last_0", "last_1", "last_2", "last_5")            # somebody has to be talked to


class Bosses:
    def __init__(self, player):
        self.p, self.said = player, None

    def chief(self, s):
        """The boss of this place, once it is there."""
        return max((m for m in s.get("monsters", ()) if m.get("chief") and m["hp"] > 0), key=lambda m: m["full"], default=None)

    def room(self, s, b):
        """How far from this boss one can heal in peace, where its blows at close quarters do not reach."""
        if s["scene"] == "kinoko_1":
            return 0                                         # it has roots, and its seeds and poison do not break a spell
        return {"last_3": 140, "last_4": 110}.get(s["scene"], b["size"] + 46)

    def note(self, what, **more):
        if self.said != (self.p.scene, what):
            self.said = (self.p.scene, what)
            self.p.log("boss", did=what, **more)

    def weight(self, s, m):
        """How many steps further I would go for this one than for another."""
        b = self.chief(s)
        if not b:
            return 0
        scene, mine = s["scene"], m["n"] == b["n"]
        if scene == "gigas_8":                               # Maggie heals him: she first, once she is there; at 1 she only sits
            hers = [o for o in s["monsters"] if o["base"] == 112 and o["hp"] > 1 and o["screen"] and o.get("open", 1)]
            return (60 if not mine else -60) if hers else (40 if mine else -90)
        if scene == "last_3":                                # when the last helper falls he calls all of them back
            if not mine and gap(m["at"], self.p.me["at"]) < 45:
                return 60                                    # but nobody fights in peace with one of them at his back
            return 60 if mine else -60 if len([o for o in s["monsters"] if o["hp"] > 0 and o["n"] != b["n"]]) < 2 else 0
        if scene == "meteo_2":
            return 80 if m["base"] == 136 else -60 if m["base"] in (133, 134, 135) else 0
        if not b.get("open", 1):
            return 0
        return 30 if mine else 0                             # those beside it come back anyway

    def turn(self, s, near):
        """What this boss asks for right now: buttons, or None when it is an ordinary fight."""
        b = self.chief(s)
        if not b:
            return None
        does = getattr(self, "at_" + s["scene"], None)
        return does(s, b) if does else None

    def urgent(self, s):
        """Something is coming that has to be run from, whatever else I had in mind."""
        b = self.chief(s)
        if not b or not self.p.me["free"]:
            return None
        does = getattr(self, "flee_" + s["scene"], None)
        return does(s, b) if does else None

    def aside(self, b, reach=1.0):
        """Out of the way of something that comes straight at me."""
        me, at = self.p.me["at"], b.get("middle", b["at"])
        a = math.atan2(me[0] - at[0], me[2] - at[2])
        for side in (1.5, -1.5):
            to = [me[0] + math.sin(a + side) * 40, me[1], me[2] + math.cos(a + side) * 40]
            if self.p.land.clear(me, to):
                break
        return self.p.steer(to)

    def away_from(self, at):
        me = self.p.me["at"]
        d = gap(me, at) or 1
        return self.p.steer([me[0] + (me[0] - at[0]) / d * 40, me[1], me[2] + (me[2] - at[-1]) / d * 40])

    # ---- run!
    def flee_kinoko_1(self, s, b):                           # the malboro breathes in
        if b["state"] == 100 and b["frame"] < 84:
            self.note("runs from the breath")
            return self.away_from(b.get("middle", b["at"]))
        if b["state"] == 101 and b["frame"] < 40:            # seeds rain down where somebody stands
            return self.aside(b)

    def flee_cave_2(self, s, b):                             # so does the cave worm, over there
        if b["state"] == 100 and b["frame"] < 127 and gap(self.p.me["at"], (0, 0, 130)) < 140:      # further away it only does it again
            self.note("runs from the breath")
            return self.away_from((0, 0, 130))

    def flee_lava_2(self, s, b):                             # right across the arena, sword first
        if b["state"] == 100 and b["frame"] < 73:
            self.note("steps out of the charge")
            return self.aside(b)

    def flee_meteo_2(self, s, b):                            # what the core shoots lands in its 20th or 39th frame, where somebody stood
        if b["state"] == 1 and 3 <= b["frame"] < {1136: 21}.get(b["spell"], 40):
            self.note("steps out of the beam")
            return self.aside(b)

    def flee_mine_3(self, s, b):                             # it gathers itself for 24 seconds; only the healthy survive what follows
        if b["state"] == 100 and b["frame"] > 430 and self.p.me["hp"] < self.p.me["full"]:
            i = self.p.slot(536)
            self.note("heals before the blast")
            if i is not None:
                self.p.begin("cure", self.p.cast(i, lambda: self.p.me["at"], 536))
                return 0

    # ---- first this, then that
    def at_city_2(self, s, b):
        """The lich is untouchable while the left sphere is dark. Any spell lights it; the right one only makes it stronger."""
        if not s.get("boss", 0) & 1:
            return None
        left = next((t for t in s.get("things", ()) if t["is"] == "SwitchSphere" and t["at"][0] < 0), None)
        i = self.p.slot(519, 523, 527)                       # Cure goes only for people and leaves it dark
        if not left or i is None:
            return None
        self.note("lights the left sphere", hp=b["hp"])
        if gap(left["at"], self.p.me["at"]) > 50:
            return self.p.walk(left["at"], 45)
        self.p.begin("sphere", self.p.cast(i, lambda: left["at"], None))
        return 0

    def at_fort_1(self, s, b):
        """Whoever stands on one of the two plates sets the saw going; near the king he does not go there himself."""
        me = self.p.me["at"]
        for x, z in ((110, 110), (-100, -110)):
            if abs(me[0] - x) < 12 and abs(me[2] - z) < 12:
                self.note("steps off the plate")
                return self.away_from((x + 1, 0, z + 1))
        return None

    def at_last_4(self, s, b):
        """Only the transformed one is really hurt, and it hits hard: be healthy before."""
        if b.get("branch") == 0 and self.p.me["hp"] < 0.7 * self.p.me["full"] and (i := self.p.slot(536)) is not None:
            self.p.begin("cure", self.p.cast(i, lambda: self.p.me["at"], 536))
            return 0
        return None

    # ---- the end of the story
    def talk(self, s):
        """Mio: walk up to her and press A."""
        if s["scene"] == "last_4" and self.p.me["at"][2] > 75:       # the fight begins once somebody comes closer
            self.note("walks up to the last one")
            to = [0, self.p.me["at"][1], 60]
            return self.p.walk(to, 5, leash=False) or self.p.steer(to)
        if s["scene"] == "tutorial_0":                       # Stiltzkin by the water: his last answer is "We'll be going now"
            him = next((t for t in s.get("things", ()) if t["is"] == "Mogri"), None)
            if not him:
                return None
            self.note("talks to Stiltzkin")
            if gap(him["at"], self.p.me["at"]) > 17:
                return self.p.walk(him["at"], 16, leash=False)
            return self.p.steer(him["at"]) if self.p.me["target"] // 1000 != 200 and s["frame"] % 40 < 6 else self.p.tap(s, 0x200, 40)
        if s["scene"] not in JOINS:
            return None
        her = next((t for t in s.get("things", ()) if t["is"] == "Mio"), None)
        to = her["at"] if her else [0, self.p.me["at"][1], -40]
        self.note("goes to Mio")
        if gap(to, self.p.me["at"]) > 14:
            return self.p.walk(to, 12, leash=False) or self.p.steer(to)
        return self.p.steer(to) | self.p.tap(s, 0x100, 20)

    def answer(self, s, w):
        """A question with three answers in the last chapter: the bot has read the diary. Which row to go to, or None."""
        if s["scene"] in ("last_0", "last_1", "last_2") and w["choices"] == 3:
            return s.get("answer")
        if s["scene"] == "tutorial_0":                       # "We'll be going now" is the last of five, then "yes" the first of two
            return w["choices"] - 1 if w["choices"] > 2 else 0
        return None
