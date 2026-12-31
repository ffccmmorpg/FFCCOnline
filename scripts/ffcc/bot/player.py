"""One player. Every game frame it looks at its own screen's state and decides which buttons are down.

Whatever takes longer than a frame (a swing, a spell, eating) is a generator that yields the buttons of each frame; it can
be broken off when something more important happens, as a person would let go of a plan.
"""
import math, random

from bosses import Bosses
from foes import BOMB, Foes
from land import Land, gap
from levels import AVOID, KEYHOLES, PLAN, Levels
from link import *
from menus import Menus
from gear import Gear
from kit import Kit
from world import World

FIRE, BLIZZARD, THUNDER, CLEAR, CURE, LIFE, SWORD = 519, 523, 527, 540, 536, 544, 504
ATTACKS = (FIRE, BLIZZARD, THUNDER)
UNITED = (550, 520, 524, 528, 560, 561, 562, 574, 554)       # attack spells put together
OPENERS = (545, 532)                                         # Holy and Gravity, put together in the command list
SPELL_OF = {256: FIRE, 257: BLIZZARD, 258: THUNDER, 261: CURE, 262: CLEAR, 263: LIFE}
FOOD, KEY, CHALICE = range(381, 393), 12, 10
IDLE, SWING, MAGIC, HURT = 0, 1, 2, 3
TYPES = {                                                    # what a player prefers; nobody is only one thing
    "fighter": dict(heal=0.30, magic=0.6, nerve=1.2, lead=1.0),
    "healer": dict(heal=0.60, magic=1.0, nerve=0.7, lead=0.4),
    "mage": dict(heal=0.40, magic=1.7, nerve=0.8, lead=0.5),
    "carrier": dict(heal=0.45, magic=0.9, nerve=0.7, lead=0.8),
}


class Player:
    def __init__(self, link, land, log, kind="fighter", seed=0, carry=False, want=None, ready=lambda: True, joint=True, invited=lambda: True):
        self.k, self.land, self.log, self.kind, self.type, self.joint = link, land, log, kind, TYPES[kind], joint
        self.dice = random.Random(seed)
        self.carries, self.invited = carry, invited
        self.without = 0                                     # since when there is no moogle
        self.menus = Menus(link, log, want, ready)
        self.act = self.act_name = None
        self.route, self.route_to, self.route_at = None, None, -999
        self.still_at, self.still_since, self.stuck = None, 0, 0
        self.lured_say = None
        self.cost = {}                                       # the most hearts one blow of each kind of creature has taken
        self.lured, self.lured_at, self.baited = None, 0, 0  # whom I am drawing out, when last, since when
        self.away, self.tried, self.fell, self.vain, self.hurry = {}, {}, {}, {}, False
        self.scene = None
        self.told = None
        self.swing, self.late, self.wide = {}, {}, {}        # of each kind of blow: how long it goes on, when it can hit for the last time, how far away
        self.rested, self.rests = {}, {}                     # when each creature ended its last blow; how long its kind rests after one
        self.count = dict(swings=0, hits=0, spells=0, joint=0, cures=0, raised=0, eaten=0, looted=0, waits=0, stuck=0, dodges=0, passed=0)
        self.worth = {}                                      # what a spell or a swing has done to this kind of monster
        self.last = {}
        self.lore, self.boss = Foes(), Bosses(self)
        self.level, self.world = Levels(self), World(self)
        self.smith, self.kit = Gear(self), Kit(self)
        self.gear, self.earned = (), False                   # what is worn, and whether anything has been played for since the last saving
        self.goal = None
        self.next_think = 0
        self.offered = None
        self.pressed_at = -99
        self.quiet = self.reads = self.hp = self.fled = 0
        self.alone = self.was_alone = False
        self.pull, self.middle = [0, 0], None
        self.blows, self.reflex, self.lost = {}, 2, None
        self.page, self.patient = 0, False
        self.wipe, self.wiped = (lambda: False), False       # a test of what comes after everybody has fallen
        self.idle, self.before_that, self.told_at = 0, None, 0
        self.why = None
        self.trail, self.heading, self.ring, self.offered = [], None, 80, None
        self.look_round = 25 + self.dice.randrange(15)
        self.back_until = self.together_since = 0
        self.ordered = False                             # have the commands been put in order once?
        self.pushed, self.inward = 0, False
        self.theirs = []                                     # where the leader was in the last frames

    @property
    def host(self):
        """The crown, as the game shows it; whoever plays alone leads, too."""
        return bool(self.s["caravan"]["host"]) or not self.s.get("friends")

    # ---- the frame
    def run(self, until):
        while not until(self.k.s):
            self.k.hold(self.frame(self.k.frame()))
        self.k.hold(0)

    def tap(self, s, buttons, every=6):
        """Down for two frames of every so many."""
        return buttons if s["frame"] % every < 2 else 0

    def frame(self, s):
        self.s, self.why = s, None                           # why: what keeps the hands still in this frame, for whoever reads the track
        if not s["online"]:
            return self.title(s)
        if s["options"]["open"]:
            return self.tap(s, B)
        if s["scene"] != self.scene:
            self.scene, self.act, self.route, self.goal, self.last = s["scene"], None, None, None, {}
            self.away.clear()
            self.fell.clear()
            self.vain.clear()
            self.log("scene", scene=s["scene"])
            self.wiped |= s["scene"] == "ffcc_2"
            self.smith.asks, self.smith.since, self.kit.next = {}, 0, 0
        if s.get("halt") and not (s.get("me") and s["me"][0]["menu"]):                                    # START in a story that cannot be skipped just stops it: go on
            return self.tap(s, START, 24)
        if not s.get("me") or s["scene"] == "world":
            return self.watch_scene(s)
        me = self.me = s["me"][0]
        self.earned = True
        for m in s.get("monsters", ()):
            self.body(m, me["at"])
        if s["prizes"]:
            self.act = None
            return self.smith.prize(s)
        self.smith.note(me)
        if me.get("shop"):
            self.act = None
            return self.smith.shop(s)
        if me["menu"] and self.act_name != "commands":
            return self.tap(s, B)
        if any(w["waits"] in (1, 2, 3) for w in s["windows"]):
            self.act = None
            self.reads += 1
            for w in s["windows"]:
                if w["waits"] == 3 and (row := self.boss.answer(s, w)) is not None and row != w["choice"]:
                    return self.tap(s, DOWN if row > w["choice"] else UP, 10)
            return self.tap(s, A if self.reads % 200 < 150 else B, 10)
        self.reads = 0
        if not s["shown"] & 1:
            return self.watch_scene(s)
        self.quiet += 1
        self.without = 0 if s.get("moogle") or not s.get("chalice") else self.without or s["frame"]
        self.trail = self.trail[-15:] + [(round(me["at"][0], 1), round(me["at"][1], 1), round(me["at"][2], 1), self.k.held)]
        self.land.frame(s, "%s/%d" % (s["scene"], s["map"]), [l["open"] for l in sorted(s["locks"], key=lambda l: l["n"])], (s.get("stage") or [])[:4 if s["scene"].startswith("mine") else 8])
        self.land.doors(s["exits"])
        self.learn(s)
        if me["hp"] <= 0:
            self.act = None
            up = min(self.friends(), key=lambda f: gap(f["at"], me["at"]), default=None)
            if up and gap(up["at"], me["at"]) > 9 and s["frame"] % 60 > 8:       # the fallen walk to whom can help them
                return self.steer(up["at"])
            return self.tap(s, A, 8)                         # struggling is all that is left
        if any(k in (0, 3, 4, 9) and t > 3 for k, t in me.get("sta", ())):
            self.act = self.act_name = None                  # frozen, shocked, stopped: each push of a direction shortens it
            return (LEFT, 0, RIGHT, 0)[s["frame"] % 4]
        if self.act_name in (None, "attack", "cast", "take") and (pad := self.boss.urgent(s)) is not None:
            if self.act_name:
                self.act = self.act_name = None
            return pad
        if self.act:
            try:
                if self.act_name not in ("dodge",) and (self.wiped or not self.wipe()) and self.quiet % 2 == 0 and self.must_dodge(s):
                    self.begin("dodge", self.dodge(s))
                return self.act.send(None)
            except StopIteration:
                self.act = self.act_name = None
        return self.decide(s)

    def title(self, s):
        p = s.get("page")
        if s["menu"]["page"]:
            self.k.hold(0)
            self.menus.step()
            return 0
        if s["mode"] == 1 and p and p[14] == 6:
            self.idle = 0 if p[8] == 2 else self.idle + 1
            if self.idle > 100:                              # waited too long: the title has gone over into the opening film
                return self.tap(s, START, 50)
            if not self.invited():
                return 0
            return 0 if p[8] != 2 else self.tap(s, UP if p[19] else A, 8)
        return self.tap(s, START, 8)

    def watch_scene(self, s):
        """A story, the flight over a level, the map: read, go on, skip what may be skipped."""
        self.act, self.quiet = None, 0
        if s["scene"] == "world" and (pad := self.world.frame(s)) is not None:
            return pad
        self.page = self.page + 1 if s["scene"] == "ffcc_2" else 0
        if 0 < self.page < 200 and self.wipe() and self.patient:
            return 0                                         # somebody else shall continue first
        if any(w["waits"] for w in s["windows"]) and s["frame"] % 24 < 12:
            return self.tap(s, A, 12)
        return self.tap(s, START if s["frame"] % 48 < 24 else A, 12)

    def begin(self, name, act):
        self.act, self.act_name = act, name
        self.route = None

    def say(self, *what, **more):
        if self.told is None or self.told[:2 if what[0] in ("goes with", "fights") else 1] != what[:2 if what[0] in ("goes with", "fights") else 1]:
            again = what[0] == self.before_that and self.s["frame"] - self.told_at < 60      # to and fro between two of them
            self.before_that, self.told, self.told_at = self.told and self.told[0], what, self.s["frame"]
            if again:
                return
            self.log("goal", goal=" ".join(map(str, what)), at=[round(v) for v in self.me["at"]], **more)

    # ---- walking
    @property
    def carry(self):
        """Do I carry the chalice? If I was told to, or if there is no moogle here (in the miasma streams): then the host does."""
        return self.carries or bool(self.without) and self.host and self.s["frame"] - self.without > 50

    def steer(self, to, frm=None):
        frm = frm or self.me["at"]
        dx, dz = to[0] - frm[0], to[-1] - frm[-1]
        d = math.hypot(dx, dz) or 1
        c, n = math.cos(self.s["yaw"]), math.sin(self.s["yaw"])
        x, z = (dx * c + dz * n) / d, (-dx * n + dz * c) / d
        return (LEFT if x > .38 else RIGHT if x < -.38 else 0) | (UP if z > .38 else DOWN if z < -.38 else 0)

    def shun(self):
        return [(m["at"], m["size"] + 14, 1.5) for m in self.foes() if m["n"] != self.goal] + [(q, 46, 40) for q in AVOID.get(self.scene, ())]

    def walk(self, to, near=6, leash=True):
        """The buttons of this frame on the way there; 0 when there is nothing more to walk."""
        s, me, now = self.s, self.me["at"], self.s["frame"]
        self.heading = to
        here = len(to) < 3 or abs(to[1] - me[1]) < 26        # on this floor, not above or below it
        if gap(me, to) <= near and here:
            self.still_at = None
            return 0
        if leash and self.waits_for_circle(to):
            self.why = "circle ends"
            self.count["waits"] += 1
            self.still_at = None
            if self.lost is None or now - self.lost[1] > 25:
                self.lost = [now, now]
            self.lost[1] = now
            if now - self.lost[0] > 60 and gap(s["chalice"]["at"], me) > 0.8 * s["circle"]:
                self.log("chalice left behind", moogle=s.get("moogle"), chalice=s["chalice"], at=me)
                self.count["left behind"] = self.count.get("left behind", 0) + 1
                self.lost = None
                self.back_until = now + 400
            return 0
        if self.still_at is None or gap(self.still_at, me) > 4 or not self.me["free"] or not self.k.held & (LEFT | RIGHT | UP | DOWN):
            self.still_at, self.still_since, self.pushed = me, now, 0
        else:
            self.pushed += 1                                 # only frames that were seen: while a way was worked out the game went on
        if self.pushed > 13 and self.still_at is not None:
            self.pushed = 0
            self.stuck += 1
            self.count["stuck"] += 1
            self.vain[self.told] = self.vain.get(self.told, 0) + 1
            if self.vain[self.told] % 7 == 6:                # seven times in vain: something else for a while
                self.give_up(now + 1500)
            others = [o for o in self.foes(26) + self.friends() + ([s["moogle"]] if s.get("moogle") else []) if gap(o["at"], me) < 16]
            here = ("smash", round(me[0] / 16), round(me[2] / 16))
            if not others and self.me["free"] and not self.me["carries"] and self.tried.get(here, 0) < 2 and not self.away.get("nothing breaks", 0) > now:
                self.tried[here] = self.tried.get(here, 0) + 1      # a crate, a fence, a cobweb? People strike what is in their way
                self.still_at = None
                self.log("smash", at=[round(v) for v in me], to=[round(v) for v in self.heading])
                self.begin("smash", self.smash(self.heading))
                return 0
            wall = gap(to, me) > 22 and self.land.blocked(me, self.heading or to, [l for l in s["locks"] if not l["open"]], not others)
            if wall:
                self.offered = None
            self.was_route = self.route
            self.route, self.still_at = None, None
            side = self.dice.choice([LEFT, RIGHT, UP, DOWN, LEFT | UP, RIGHT | DOWN])
            self.begin("free", self.keep(side, 7))
            if True:
                mog = s.get("moogle")
                self.log("stuck", wall=wall, trail=self.trail[-12:], moogle=mog and [round(v, 1) for v in mog["at"]], at=[round(v) for v in me], to=[round(v) for v in to], goal=self.told, route=[[round(v) for v in q] for q in (self.was_route or [])[:9]], yaw=round(self.s["yaw"], 2), pressed=names(self.k.held), whole=self.land.whole)
            return side
        if here and gap(me, to) < 70 and self.land.clear(me, to):
            self.route = None
            return self.steer(to)
        if self.route is None or now - self.route_at > (40 if self.foes(90) else 150) or gap(self.route_to, to) > 12:
            self.route, self.route_to, self.route_at = self.land.path(me, to, self.shun()), to, now
        if not self.route:
            if self.land.walls and now - self.away.get("forgot", 0) > 500:       # walled in by walls I only guessed
                self.away["forgot"] = now
                self.land.forget()
            self.why = "no way"
            return self.steer(to) if here and gap(me, to) < 60 else 0
        i = min(range(len(self.route)), key=lambda i: gap(self.route[i], me) + 2 * max(0, abs(self.route[i][1] - me[1]) - 8))
        for j in range(min(i + 7, len(self.route) - 1), i, -1):
            if j == i + 1 or self.land.clear(me, self.route[j]):
                self.heading = self.route[j]
                return self.steer(self.route[j])
        return self.steer(to)

    def give_up(self, until):
        """What I was after cannot be reached, whatever the picture of the ground says."""
        if not self.told or self.told[0] is None:            # nothing has been said yet
            return
        what, at = str(self.told[0]).split()[0], self.told[1:]
        self.log("gives up", thing=what, at=at)
        if what in ("chest", "exit", "key") and len(at) == 3:
            self.away[what, at[0], at[2]] = until
        elif what == "hunt" and len(at) == 3:
            m = min(self.foes(), key=lambda m: gap(m["at"], at), default=None)
            if m:
                self.away["foe", m["n"]] = until
        elif what == "fights":
            self.away["foe", at[0]] = until
        elif what == "brings":
            self.away["lock", at[0]] = until
        elif what == "picks":
            i = min((i for i in self.s["items"] if i["n"] == at[0]), key=lambda i: gap(i["at"], self.me["at"]), default=None)
            if i:
                self.away["loot", round(i["at"][0]), round(i["at"][-1])] = until
        self.offered = None

    def waits_for_circle(self, to):
        """The miasma hurts outside of the chalice's circle: nobody walks out of it."""
        c, r = self.s.get("chalice"), self.s.get("circle") or 0
        if not c or r < 10 or self.me["carries"] // 1000 == CHALICE:
            return False
        d, me = gap(c["at"], self.me["at"]), self.me["at"]
        return d > 0.86 * r and gap(to, me) > 0 and (to[0] - me[0]) * (me[0] - c["at"][0]) + (to[-1] - me[-1]) * (me[-1] - c["at"][-1]) > 0

    def keep(self, buttons, frames):
        for _ in range(frames):
            yield buttons

    # ---- what is there
    def foes(self, within=None):
        me = self.me["at"]
        out = [m for m in self.s.get("monsters", ()) if m["hp"] > 0 and m["screen"] and self.away.get(("foe", m["n"]), 0) < self.s["frame"] and (m["at"][0] or m["at"][2] or m.get("chief"))]
        if within is not None:
            out = [m for m in out if gap(m["at"], me) < within + m["size"] * bool(m.get("chief")) and abs(m["at"][1] - me[1]) < (60 if m.get("chief") else 14)]
        return sorted(out, key=lambda m: gap(m["at"], me))

    def friends(self, alive=True):
        return [f for f in self.s.get("friends", ()) if f["full"] > 0 and (f["hp"] > 0) == alive]

    def slot(self, *items):
        """Where in the command list one of these is; an item number, or a spell's through its magicite."""
        for i, item in enumerate(self.me["commands"]):
            if i >= 2 and item and (item in items or SPELL_OF.get(item) in items):
                return i
        return None

    def mark(self, what, m):
        """What is remembered of a creature: apart for the time in which it is open."""
        return what, m["base"], bool(self.lore.closed(m))

    def learn(self, s):
        """How much what I did was worth, from what is seen."""
        now = {m["n"]: m for m in s.get("monsters", ())}
        for n, m in now.items():
            before = self.last.get(n)
            if before and (before["state"] == 1) != (m["state"] == 1):       # how long it rests from one blow to the next
                if m["state"] != 1:
                    self.rested[n] = s["frame"]
                    k = before["base"], before["spell"]
                    self.swing[k] = max(self.swing.get(k, 0), before["frame"])       # and how long a blow of this kind goes on
                elif n in self.rested and s["frame"] - self.rested[n] < 90:
                    self.rests.setdefault(m["base"], []).append(s["frame"] - self.rested[n])
                    del self.rests[m["base"]][:-6]
            if before and before["hp"] > 0 >= m["hp"]:
                self.fell[n] = s["frame"]
            if before and m["hp"] < before["hp"] and gap(m["at"], self.me["at"]) < 45 and self.act_name == "attack":
                k = self.mark("hit", m)
                self.worth[k] = 0.7 * self.worth.get(k, before["hp"] - m["hp"]) + 0.3 * (before["hp"] - m["hp"])
                self.count["hits"] += 1
        if self.me["hp"] < self.hp:
            for m in self.foes(40):
                if m["state"] == 1 and 3 < m["frame"] < 60 and not self.me["sta"] and gap(m["at"], self.me["at"]) < m["size"] + 24:
                    k = m["base"], m["spell"]
                    self.cost[m["base"]] = max(self.cost.get(m["base"], 0), self.hp - self.me["hp"])
                    self.blows[k] = min(self.blows.get(k, 99), m["frame"])
                    self.late[k] = max(self.late.get(k, 0), min(m["frame"], self.blows[k] + 14))
                    self.wide[m["base"]] = max(self.wide.get(m["base"], 0), min(gap(m["at"], self.me["at"]), 50))
                    break
        self.hp = self.me["hp"]
        self.last = now

    # ---- danger
    def must_dodge(self, s):
        """A monster is about to strike and I am where it will land."""
        me = self.me
        if not me["free"] and me["state"] != MAGIC:
            return None
        for m in self.foes(46):
            if m["state"] != 1 or not 2 + self.reflex <= m["frame"] < self.lands(m):
                continue
            if gap(m["at"], me["at"]) < (self.safe(m) - 4 if self.strong(m) else m["size"] + 18):
                key = ("dodge", m["n"])
                if self.away.get(key, 0) < s["frame"]:
                    self.away[key] = s["frame"] + 25
                    self.reflex = self.dice.randrange(5)
                    if self.dice.random() < (0.3 if self.light(m) else 0.9) / max(1, self.type["nerve"]):        # not every blow is seen in time
                        self.from_whom = m
                        return m
        return None

    def strong(self, m):
        """A few of its blows and I lie there: by its strength, or by what it has cost me before."""
        full, k = self.me["full"], (m["base"], m["spell"])
        if m.get("chief") or k in self.swing and k in self.late and self.swing[k] - self.late[k] < 12:
            return False                                     # bosses are fought by their own rules; others leave no opening
        return not self.light(m) and full > 0 and min(self.lore.deadly(m, dict(self.me, hp=full)), full / max(1, self.cost.get(m["base"], 1))) < 5.5

    def safe(self, m):
        """From how far away its blows only meet air: a guess, or what they have reached before."""
        return max(m["size"] + 30, self.wide.get(m["base"], 0)) + 3

    def light(self, m):
        """Its blows are only scratches: whoever keeps stepping back from those is struck from behind by the next one."""
        return not m.get("chief") and self.me["hp"] >= 3 and self.lore.deadly(m, self.me) >= 3 and self.lore.deadly(m, dict(self.me, hp=self.me["full"])) >= 7

    def dodge(self, s):
        self.count["dodges"] += 1
        n, side = self.from_whom["n"], self.dice.choice((1, -1))
        for _ in range(24):
            m = self.foe(n)
            if not m or m["state"] != 1 or m["frame"] > self.lands(m):
                return
            me, at = self.me["at"], m["at"]
            if gap(me, at) > (self.safe(m) if self.strong(m) else m["size"] + 24):
                yield 0
                continue
            a = math.atan2(me[0] - at[0], me[2] - at[2]) + side * 0.7
            to = [me[0] + math.sin(a) * 20, me[1], me[2] + math.cos(a) * 20]
            if not self.land.clear(me, to):
                side = -side
                to = [me[0] + math.sin(a + side * 1.4) * 20, me[1], me[2] + math.cos(a + side * 1.4) * 20]
            yield self.steer(to)

    def body(self, m, me):
        """A big one is struck at its nearest part that a blade reaches: the foot, or the head when it hangs down."""
        if not m.get("parts") or "middle" in m:
            return
        m["middle"] = m["at"]
        low = [q for q in m["parts"] if q[1] - q[4] < me[1] + 24 and q[1] + q[4] > me[1] - 6]
        q = min(low or m["parts"], key=lambda q: math.hypot(q[0] - me[0], q[2] - me[2]) - q[3])
        m["high"] = not low
        m["at"], m["size"] = [q[0], me[1] if low else q[1], q[2]], max(4, q[3])

    # ---- the choice
    def decide(self, s):
        me, now = self.me, s["frame"]
        if not me["free"]:
            return 0
        if s.get("town") and s["scene"] != "world":
            return self.smith.town(s)
        if self.quiet < self.look_round:                     # where am I, who is here?
            return 0
        if any(t["is"] == "ManaTree" and gap(t["at"], me["at"]) < 260 for t in s.get("things", ())) and not self.foes():
            self.say("the letters are read")                 # beside the tree, the moogle with the post: "A: Done"
            return self.tap(s, B if me["menu"] else A, 40)   # our own menu still open would take every A
        carried = me["carries"]
        share = me["hp"] / max(1, me["full"])
        near = self.foes(75)
        close = [m for m in near if gap(m["at"], me["at"]) < 30]
        if not self.wiped and self.wipe():
            if carried:
                self.begin("drop", self.put_down())
                return 0
            c = s.get("chalice")                             # out into the miasma, or beside a monster when the moogle comes along
            foe = min([m for m in self.foes() if not c or s.get("moogle", {}).get("carries") or gap(m["at"], c["at"]) > 1.5 * s["circle"]] or [None], key=lambda m: m and gap(m["at"], me["at"]))
            self.say("lets itself be beaten")
            return self.walk(foe["at"], 14, leash=False) if foe else 0
        # stay alive
        if carried and share <= 0.4 and close and (self.slot(CURE) or self.slot(*FOOD)):
            self.begin("drop", self.put_down())              # the key can lie there for a moment
            return 0
        calm = not near and not self.act and me["free"] and now > self.away.get("healing", 0)      # magic costs nothing: whole into the next fight
        chief = self.boss.chief(s)
        weak = share <= (0.65 if chief and me["full"] <= 12 else 0.55) or chief and share < 0.8 and self.lore.deadly(chief, me) < 2.2      # before a boss: one more blow like that and it gets close
        if carried // 1000 != KEY and (weak or calm and share < 0.85 and self.slot(CURE)):
            if calm:
                self.away["healing"] = now + 60
            i = self.slot(CURE)
            if i is None:
                i = self.slot(*FOOD)
            if i is not None:
                pursuers = [m for m in s.get("monsters", ()) if m["hp"] > 0 and m["screen"] and abs(m["at"][1] - me["at"][1]) < 60 and gap(m.get("middle", m["at"]), me["at"]) < (self.boss.room(s, m) if m.get("chief") else 44)]
                if any(k == 2 for k, _ in me.get("sta", ())):
                    pursuers = []                            # slowed: nobody gets away like that, but the spell takes no longer than ever
                if not pursuers or now - self.fled > 420:
                    self.fled = now
                if not pursuers:
                    pass
                elif now - self.fled < 150:                  # with them at his heels no spell gets finished: first away from all of them
                    self.say("gets away to heal")
                    return self.flee(pursuers)
                elif now - self.fled > 260:
                    self.fled = now
                if pursuers and (food := self.slot(*FOOD)) is not None:
                    i = food                                 # eating is quicker
                if self.slot(CURE) == i:
                    self.begin("cure", self.cast(i, lambda: self.me["at"], CURE))
                else:
                    self.begin("eat", self.eat(i))
                return 0
        if (pad := self.help_friends(s, near)) is not None:
            return pad
        if self.carry and self.friends() and s.get("chalice") and (self.carries or not self.host):      # (a host in the stream leads the way with it, as if alone)
            return self.carrier(s, close)
        keeps = self.level.needs if now - self.level.asked < 150 else None       # (unless I have turned to something else since)
        # for a plate, a mushroom, a hole: not to be put down just because nobody carries here
        if carried // 1000 == CHALICE and (not self.carry and keeps != "chalice" or close):
            self.begin("drop", self.put_down())
            return 0
        if (m := s.get("moogle")) and not self.carry and not carried and keeps != "chalice" and s.get("chalice") and self.host and not m["away"] and now > self.away.get("moogle", 0):
            if m["stays"]:                                   # X: "you carry it"
                self.away["moogle"] = now + 60
                self.log("moogle", did="called")
                self.begin("call", self.push(X))
                return 0
        if carried and carried // 1000 not in (CHALICE, KEY) and not (carried // 1000 == 13 and keeps == "pot" and not close):
            self.begin("drop", self.put_down())
            return 0
        if self.must_dodge(s):
            self.begin("dodge", self.dodge(s))
            return 0
        c = s.get("chalice")                                 # left outside of the circle: into it again, before anything else
        self.inward = self.inward and bool(c) and gap(c["at"], me["at"]) > 0.75 * s["circle"]       # really inside before I turn round again: to and fro at its edge costs a heart each time
        if c and carried // 1000 != CHALICE and s["circle"] > 10 and gap(c["at"], me["at"]) > (0.75 if self.inward else 1.05) * s["circle"] and (self.friends() or s.get("moogle")) and not [m for m in close if m["state"] == 1]:
            if gap(me["at"], c["at"]) < 60 or self.land.path(me["at"], c["at"]):
                self.inward = True
                self.say("goes back into the circle")
                return self.walk(c["at"], 0.6 * s["circle"], leash=False)
        if self.back_until > now and s.get("chalice"):       # back to the chalice: then he gets going again
            if gap(s["chalice"]["at"], me["at"]) > 16:
                self.say("goes back to the chalice")
                return self.walk(s["chalice"]["at"], 12, leash=False)
            self.back_until = 0
        burning = [m for m in s.get("monsters", ()) if m["hp"] <= 0 and self.lore.flags(m) & BOMB and now - self.fell.get(m["n"], -999) < 75 and gap(m["at"], me["at"]) < 34 and m["screen"]]
        if burning:                                          # a bomb goes off once it is beaten
            self.say("runs from the bomb")
            return self.back_off(burning[0])
        if carried // 1000 != KEY and (pad := self.boss.turn(s, near)) is not None:
            return pad
        near = [m for m in near if m.get("open", 1)]         # the others cannot be hit just now, whatever one does
        if near and carried // 1000 != KEY:
            return self.fight(s, near)
        self.goal = None
        if not near and (pad := self.kit.turn(s)) is not None:
            return pad
        return self.travel(s)

    def carrier(self, s, close):
        """Holds the chalice in the middle of the others, a little ahead of them, and lets them fight."""
        me, at = self.me, self.me["at"]
        if me["carries"] // 1000 != CHALICE:
            if me["carries"]:
                self.begin("drop", self.put_down())
                return 0
            if close and close[0]["state"] == 1:
                return self.fight(s, close)
            c = s["chalice"]["at"]
            self.say("takes the chalice")
            if gap(c, at) < 13:
                self.begin("chalice", self.take("chalice", c))
                return 0
            return self.walk(c, 8, leash=False)
        others = [f["at"] for f in self.friends()]
        r = s["circle"]
        others = [o for o in others if gap(o, at) < 2.2 * r] or [min(others, key=lambda o: gap(o, at))]
        x, z = (sum(o[i] for o in others) / len(others) for i in (0, 2))
        self.pull = [0.93 * p + 0.07 * (n - o) for p, n, o in zip(self.pull, (x, z), self.middle or (x, z))]
        self.middle = (x, z)
        lead = min(20.0, 12 * math.hypot(*self.pull))
        d = math.hypot(*self.pull) or 1
        to = min(others, key=lambda o: math.hypot(o[0] - x, o[2] - z))
        to = [x + self.pull[0] / d * lead, to[1], z + self.pull[1] / d * lead]
        self.say("carries the chalice")
        if close and gap(close[0]["at"], at) < 20 and gap(to, at) < 20:
            return self.back_off(close[0])
        return self.walk(to if self.land.near(to) else others[0], 14, leash=False)

    def flee(self, them):
        """Where they are not, there is room and the circle still reaches."""
        at, c, best = self.me["at"], self.s.get("chalice"), None
        for k in range(16):
            a = k * math.tau / 16
            to = [at[0] + math.sin(a) * 34, at[1], at[2] + math.cos(a) * 34]
            if not self.land.clear(at, to):
                continue
            worth = min(gap(m["at"], to) for m in them) + 0.3 * sum(gap(m["at"], to) for m in them) / len(them)
            if c and self.me["carries"] // 1000 != CHALICE:
                worth -= 3 * max(0, gap(to, c["at"]) - 0.85 * self.s["circle"])
            if best is None or worth > best[0]:
                best = (worth, to)
        return self.steer(best[1]) if best else self.back_off(them[0])

    def back_off(self, m):
        a = math.atan2(self.me["at"][0] - m["at"][0], self.me["at"][2] - m["at"][2])
        c = self.s.get("chalice")
        to = [self.me["at"][0] + math.sin(a) * 30, self.me["at"][1], self.me["at"][2] + math.cos(a) * 30]
        if c and gap(to, c["at"]) > 0.8 * self.s["circle"]:
            to = c["at"]
        return self.steer(to)

    # ---- the others
    def help_friends(self, s, near):
        me = self.me["at"]
        fallen = [f for f in self.friends(False) if gap(f["at"], me) < (900 if not near else 260)]
        if fallen:
            f = min(fallen, key=lambda f: gap(f["at"], me))
            others = [o for o in self.friends() if gap(o["at"], f["at"]) < gap(me, f["at"]) - 5]
            around = [m for m in near if gap(m["at"], f["at"]) < 40]
            if (i := self.slot(LIFE)) is not None and gap(f["at"], me) < 85 and not [m for m in near if gap(m["at"], me) < 28]:
                self.say("raises", f["name"], "with Life")
                self.count["raised"] += 1
                self.begin("raise", self.cast(i, lambda: self.friend_at(f), LIFE))
                return 0
            key = ("way", f["id"])
            if self.away.get(key, (0, False))[0] < s["frame"]:
                self.away[key] = (s["frame"] + 75, gap(f["at"], me) < 40 or bool(self.land.path(me, f["at"])))
            on_him = [m for m in around if gap(m["at"], f["at"]) < 24 and gap(m["at"], me) < 60]
            if on_him and gap(f["at"], me) > 11:             # it stands over the fallen one: away with it first
                return self.fight(s, on_him)
            if self.away[key][1] and not others and len(around) < 2 + (self.kind == "healer"):
                self.say("helps", f["name"], "up")
                self.goal = "up"
                return self.walk(f["at"], 10)
        i = self.slot(CURE)
        if i is not None and not [m for m in near if gap(m["at"], me) < 24]:
            hurt = [f for f in self.friends() if f["hp"] / f["full"] <= self.type["heal"] and gap(f["at"], me) < 85 and self.away.get(("cure", f["id"]), 0) < s["frame"]]
            if hurt:
                f = min(hurt, key=lambda f: f["hp"] / f["full"])
                self.away["cure", f["id"]] = s["frame"] + 100              # another healer may have been quicker
                self.say("cures", f["name"], hp=f["hp"])
                self.count["cures"] += 1
                self.begin("cure", self.cast(i, lambda: self.friend_at(f), CURE))
                return 0
        return self.join_in(s, near)

    def friend_at(self, f):
        return next((o["at"] for o in self.s.get("friends", ()) if o["id"] == f["id"] and o["slot"] == f["slot"]), None)

    def recipe(self, first, second):
        """What two spells become, the starter's first."""
        for r in self.k.joint:
            if r[0] == first and r[3] == second and not r[6]:
                return r[12]
        return 0

    def join_in(self, s, near):
        """A friend's ring lies on a monster: put mine on top, if that is worth more than what I could do alone."""
        if not self.joint:
            return None
        me = self.me["at"]
        for f in self.friends():
            if not f.get("stands") or f.get("state") != MAGIC or not f.get("charged") or gap(f["aim"], me) > 100:
                continue
            key = ("join", f["id"])
            if self.away.get(key, 0) > s["frame"]:
                continue
            under = [m for m in self.foes() if gap(m["at"], f["aim"]) < 14]
            first = f["spell"]
            self.away[key] = s["frame"] + 90
            if not under or [m for m in near if gap(m["at"], me) < 26]:
                continue
            toughest = max(under, key=lambda m: m["hp"])
            does, sp, becomes = self.lore.best_joint(toughest, first, [sp for sp in ATTACKS + (LIFE,) if self.slot(sp) is not None])
            if not sp or not does:                           # it would do nothing to this one
                continue
            i, left = self.slot(sp), toughest["hp"]
            worth = 0.25 + 0.3 * (left > 5) + 0.25 * (left > 10) + 0.2 * (len(under) > 1) + (left > 4) * self.lore.opens(toughest, becomes)
            if self.dice.random() > worth * min(1.2, self.type["magic"]):
                self.count["passed"] += 1
                self.log("joint", did="passed", worth=round(worth, 2))
                continue
            self.say("joins", f["name"], "with", sp, becomes=becomes, foe=self.lore.name(toughest))
            self.count["joint"] += 1
            self.begin("join", self.cast(i, lambda: next((o["aim"] for o in self.s["friends"] if o["id"] == f["id"] and o.get("state") == MAGIC), None), sp, follow=f["id"]))
            return 0
        return None

    # ---- fighting
    def fight(self, s, near):
        me, now = self.me["at"], s["frame"]
        friends = self.friends()

        def price(m):
            others = sum(gap(f["at"], m["at"]) < 24 for f in friends)
            presses = any(f["hp"] <= f["full"] * 0.4 and gap(f["at"], m["at"]) < 30 for f in friends)
            return gap(m["at"], me) + 14 * max(0, others - 1) - 20 * presses - 12 * (m["n"] == self.goal) - 2 * (m["full"] - m["hp"]) - self.lore.notice(m) - self.boss.weight(s, m)
        foe = min(near, key=price)
        self.goal = foe["n"]
        self.say("fights", foe["n"], name=self.lore.name(foe), hp=foe["hp"], left=len(self.foes()))
        d = gap(foe["at"], me)
        if now >= self.next_think:
            self.next_think = now + 20 + self.dice.randrange(12)
            if self.spell(s, foe, near, d, friends):
                return 0
        if foe.get("high"):                                  # nothing of it is within reach just now: near by, but not under it
            self.boss.note("waits for it to come down", foe=self.lore.name(foe))
            return self.walk(foe["at"], 40) if d > 60 else self.back_off(foe) if d < 24 else 0
        reach = foe["size"] + 10
        if self.lore.electric(foe, s) and self.me["hp"] > 1:       # not with the blade: a ring of my weapon's own, or as a last resort
            if d < 26 and foe["state"] == 0:
                return self.back_off(foe)
            if self.away.get("focus", 0) < now and 26 <= d < min(60, self.ring - 3):
                self.away["focus"] = now + 30
                self.count["focus"] = self.count.get("focus", 0) + 1
                self.begin("focus", self.cast(0, lambda: next((m["at"] for m in self.s["monsters"] if m["n"] == foe["n"] and m["hp"] > 0), None), SWORD, foe=foe))
                return 0
        careful = self.lore.deadly(foe, self.me) < 3 and foe["full"] > 4     # two more like that and I lie there: one blow at a time, and out again
        if careful and foe["state"] != 1 and self.away.get("struck", 0) > now and d < self.lore.reach(foe) + 12:
            return self.back_off(foe)
        if self.strong(foe):
            if foe["n"] != self.lured or now - self.lured_at > 60:
                self.lured, self.baited = foe["n"], now      # a new one, or again after a while: it gets the first move
            self.lured_at = now
            if self.lured_say != foe["n"]:
                self.lured_say = foe["n"]
                self.log("strong", foe=self.lore.name(foe), might=foe["might"], takes=round(self.lore.deadly(foe, self.me), 1), cost=self.cost.get(foe["base"]))
            most = self.opening(foe, d - reach)              # a strong one: let it strike into the air, then in, and out again in time
            if most:
                self.baited = now
            elif d < 90 and now - self.baited < 160:
                keep = self.safe(foe)
                if d < (keep if foe["state"] == 1 else foe["size"] + 14):
                    return self.back_off(foe)
                return self.walk(foe["at"], keep + 1) if d > keep + 4 else 0
            elif d <= reach + 2:
                self.baited = now - 60                       # it does not want to: then I begin
            if d <= reach + 2:
                self.begin("attack", self.attack(foe["n"], reach, most or 1))
                return self.act.send(None)
        if foe["state"] == 1 and foe["frame"] < self.lands(foe) - 2 and reach + 2 < d < reach + 16 and not self.light(foe):
            return 0                                         # just outside of its reach
        if d <= reach + 2:
            if foe["state"] == 1 and foe["frame"] < self.lands(foe) and not self.light(foe) and not self.must_dodge(s):
                return self.back_off(foe)                    # let it strike first, then it is open
            self.away["struck"] = now + 50
            self.begin("attack", self.attack(foe["n"], reach, 1 if careful else 3))
            return self.act.send(None)
        # not into its face: around to the side when somebody else has its attention, or when it looks at me
        to = foe["at"]
        look = math.remainder(math.atan2(me[0] - foe["at"][0], me[2] - foe["at"][2]) - foe["turn"], math.tau)
        if d < 46 and abs(look) < 0.8 and foe["state"] == 0 and (self.type["nerve"] < 1.1 or foe["full"] >= 40):
            a = foe["turn"] + (1.7 if look >= 0 else -1.7)
            side = [foe["at"][0] + math.sin(a) * reach, foe["at"][1], foe["at"][2] + math.cos(a) * reach]
            if self.land.clear(me, side):
                to = side
        pad = self.walk(to, 2)
        if pad == 0 and not self.act:                        # the circle ends before it: let it come
            self.away["foe", foe["n"]] = now + 60 if self.quiet % 200 > 190 else 0
        return pad

    def opening(self, m, far):
        """Is there time for a blow? Struck while it rests, a strong one answers at once; struck in the end of its own swing it
        rests as always, and I am away again. So mine must land in there: half of the steps, and 10 frames for the blade."""
        k = m["base"], m["spell"]
        if m["state"] != 1 or m["frame"] < self.late.get(k, self.lands(m) + 7):
            return 0
        return int(m["frame"] + max(0, far) / 2 + 10 <= self.swing.get(k, 46) + 2)

    def spell(self, s, foe, near, d, friends):
        """Magic or the sword? Both are worth what they do in the time they take; joint magic counts the time of two."""
        safe = not [m for m in near if gap(m["at"], self.me["at"]) < 26]
        opener = self.joint and friends and self.lore.closed(foe) and foe["hp"] > 4
        have = [(i, sp) for sp in ATTACKS + OPENERS + UNITED + ((LIFE,) if opener else ()) if (i := self.slot(sp)) is not None]
        if not have or not safe or d > self.ring - 3:
            return False
        hp, lore = foe["hp"], self.lore
        grouped = [m for m in near if gap(m["at"], foe["at"]) < 13]
        hit = self.worth.get(self.mark("hit", foe), 1 if lore.closed(foe) or foe["guard"] > 12 else 2)
        by_sword = min(hp, hit) / (12 + max(0, d - 16) / 1.6) * (0.25 if lore.electric(foe, s) else 0.6 if lore.deadly(foe, self.me) < 3 else 1)
        best = None
        for i, sp in have:
            does = lambda m: self.worth.get(self.mark(sp, m), lore.guess(m, sp))
            alone = sum(min(m["hp"], does(m)) for m in grouped) / 48 + (hp > does(foe)) * lore.stuns(foe, sp) * min(2, hit) / 48 + (hp > 2) * 5 * lore.opens(foe, sp) / 48
            mates = [f for f in friends if gap(f["at"], foe["at"]) < 90 and f.get("state", 0) == 0 and not [m for m in near if gap(m["at"], f["at"]) < 22]] if self.joint else []
            both = 0
            if mates and hp > 1.5 * does(foe):               # two people's time; what the other one has is not known, so the best of what may become of it
                gain = lambda m: self.worth.get(self.mark("joint", m), lore.best_joint(m, sp, ATTACKS + (LIFE,))[0])
                both = sum(min(m["hp"], gain(m)) for m in grouped) / (2 * 55)
            for value, wait in ((0 if sp == LIFE else alone, 0), (both if sp not in OPENERS + UNITED else 0, 1)):
                value *= self.type["magic"] * self.dice.uniform(0.6, 1.4)        # today's mood
                if best is None or value > best[0]:
                    best = (value, i, sp, wait)
        if best[0] <= by_sword:
            return False
        _, i, sp, wait = best
        self.log("spell", spell=sp, wait=wait, foe=foe["n"], hp=hp, grouped=len(grouped), value=round(best[0], 3), sword=round(by_sword, 3))
        self.begin("cast", self.cast(i, lambda: next((m["at"] for m in self.s["monsters"] if m["n"] == foe["n"] and m["hp"] > 0), None), sp, patience=55 if wait else 0, foe=foe))
        return True

    def select(self, i):
        for _ in range(40):
            now = self.me["command"]
            if now == i:
                return
            n = max(1, len(self.me["commands"]))
            yield (L | R) if i == 0 else R if (i - now) % n <= n // 2 else L
            yield (L | R) if i == 0 else R if (i - now) % n <= n // 2 else L
            yield 0
            yield 0

    def attack(self, n, reach, most=3):
        """Up to three blows in the weapon's rhythm; the later ones only while it is still there and nothing is coming."""
        yield from self.select(0)
        want = min(most, 1 + (self.dice.random() < 0.9) + (self.dice.random() < 0.8))
        m = self.foe(n)
        if not m:
            return
        b = self.steer(m["at"])
        yield b
        yield b
        self.count["swings"] += 1
        yield A
        yield A
        for _ in range(8):
            if self.me["state"] == SWING:
                break
            yield 0
        beat = self.me.get("beat") or [[0, 0, 0, 0]] * 3
        for blow in range(want - 1):
            first, last, on, _ = beat[blow]
            if last <= first:
                break
            press = first + self.dice.randrange(max(1, min(4, last - first)))
            while self.me["state"] == SWING and self.me["frame"] < press:
                yield 0
            m = self.foe(n)
            coming = [o for o in self.foes(36) if o["state"] == 1 and o["frame"] < self.lands(o) and not self.light(o)]
            if self.me["state"] != SWING or not m or gap(m["at"], self.me["at"]) > reach + 14 or coming and self.dice.random() < 0.7:
                break                                        # it lifts its weapon, or lies there: enough
            self.count["swings"] += 1
            before = self.me["frame"]
            yield A
            yield A
            for _ in range(30):                              # into the next blow
                if self.me["state"] != SWING or self.me["frame"] < before:
                    break
                yield 0
            else:
                break
            self.count["chained"] = self.count.get("chained", 0) + (self.me["state"] == SWING)
        for _ in range(45):
            if self.me["state"] != SWING:
                break
            yield 0

    def smash(self, to, blows=3):
        """Some blows at whatever stands there."""
        yield from self.select(0)
        for _ in range(blows):
            b = self.steer(to)
            yield b
            yield b
            yield A
            yield A
            for _ in range(40):
                yield 0
                if _ > 6 and self.me["state"] != SWING:
                    break

    def foe(self, n):
        return next((m for m in self.s.get("monsters", ()) if m["n"] == n and m["hp"] > 0), None)

    def lands(self, m):
        """The frame of its swing in which this blow of this creature hits: known once it has hit us."""
        return self.blows.get((m["base"], m["spell"]), 16)

    def cast(self, i, where, spell, patience=0, foe=None, follow=None):
        """A held: charge, lead the ring there, let go. patience: how long a friend may take to add a ring of theirs."""
        yield from self.select(i)
        if self.me["command"] != i:
            return
        self.count["spells"] += 1
        started, on_it, hp = self.s["frame"], 0, self.me["hp"]
        yield A
        joined, close = 0, None
        while self.s["frame"] - started < 220:
            to = where()
            if self.s["frame"] - started > 6 and self.me["state"] != MAGIC:
                return                                       # struck, or it cannot be cast
            lost = hp - self.me["hp"]                        # poison: a heart less and less, but it does not break the spell; a cure is what helps
            if to is None or not follow and spell not in (CURE, LIFE) and (lost > 1 or lost and self.me["hp"] <= 2):
                if follow and self.me["charged"]:            # the starter has let go: it goes off by itself or I am free
                    for _ in range(12):
                        if self.me["state"] != MAGIC:
                            return
                        yield A
                yield B
                yield B
                return
            pad = A
            if self.me["charged"]:
                off = gap(self.me["aim"], to)
                if off > 3:
                    if not close or off < close[0] - 1:
                        close = [off, self.s["frame"]]
                    elif self.s["frame"] - close[1] > 30:    # the ring does not go that far
                        self.ring = min(self.ring, max(30, gap(self.me["aim"], self.me["at"])))
                        self.log("out of reach", ring=round(self.ring), foe=foe and foe["n"])
                        if foe:
                            self.away["foe", foe["n"]] = self.s["frame"] + 150
                        yield B
                        yield B
                        return
                    pad |= self.steer(to, self.me["aim"])
                    on_it = 0
                else:
                    on_it += 1
                    mates = [f for f in self.friends() if f.get("state") == MAGIC and f.get("charged") and gap(f["aim"], self.me["aim"]) < 18 and f["id"] != follow]
                    joined = joined + 1 if mates else 0
                    if follow:
                        if on_it > 110:
                            break
                    elif joined > 6 or on_it > (patience if patience and self.friends() else 2):
                        break
            yield pad
        before = {m["n"]: (m["hp"], self.mark("joint" if joined else spell, m)) for m in self.s.get("monsters", ()) if gap(m["at"], self.me["aim"]) < 20}
        if joined:
            self.count["joint"] += 1
            self.log("joint", did="starter", spell=spell)
        yield 0
        for _ in range(50):
            if self.me["state"] == IDLE and _ > 25:
                break
            yield 0
        if foe:
            for m in self.s.get("monsters", ()):
                if m["n"] in before and m["hp"] < before[m["n"]][0]:
                    self.worth[before[m["n"]][1]] = before[m["n"]][0] - m["hp"]
                    if joined:
                        self.log("joint", did="hit", foe=m["n"], damage=before[m["n"]][0] - m["hp"])

    def eat(self, i):
        yield from self.select(i)
        hp = self.me["hp"]
        yield A
        yield A
        for _ in range(60):
            yield 0
            if self.me["hp"] > hp:
                break
        self.count["eaten"] += 1
        self.log("ate", hp=self.me["hp"], before=hp)

    def push(self, button):
        yield button
        yield button
        for _ in range(4):
            yield 0

    def put_down(self):
        yield B
        yield B
        for _ in range(16):
            yield 0

    def take(self, what, at, button=B):
        """Up to it, looking at it, and the button."""
        if what == "chest" and self.tried.get((what, round(at[0]), round(at[-1])), 0) % 4:
            c, n = math.cos(self.s["yaw"]), math.sin(self.s["yaw"])      # missed: stand so that one of the eight directions leads straight to it
            dx, dz = self.me["at"][0] - at[0], self.me["at"][-1] - at[-1]
            a = round(math.atan2(-dx * n + dz * c, dx * c + dz * n) / (math.pi / 4)) * math.pi / 4
            x, z = 17 * math.cos(a), 17 * math.sin(a)
            spot = [at[0] + x * c - z * n, at[1], at[-1] + x * n + z * c]
            for _ in range(20):
                if gap(self.me["at"], spot) < 2.5:
                    break
                yield self.steer(spot)
        still = 0
        for _ in range(30):
            before = self.me["at"]
            if gap(before, at) < 7 or still > 1:             # touched: what is solid lets nobody come nearer
                break
            yield self.steer(at)
            still = still + 1 if gap(self.me["at"], before) < 0.7 and gap(self.me["at"], at) < 18 else 0
        yield self.steer(at)
        yield 0
        yield 0
        yield button
        yield button
        had = self.me["carries"]
        for _ in range(22):
            yield 0
            if self.me["carries"] != had:
                break
        key = (what, round(at[0]), round(at[-1]))
        self.tried[key] = self.tried.get(key, 0) + 1
        if self.tried[key] % 4 == 0:
            self.away[key] = self.s["frame"] + 900
            self.log("gives up", thing=what, at=[round(v) for v in at])

    # ---- the way through the level
    def travel(self, s):
        me, now, at = self.me, s["frame"], self.me["at"]
        friends = self.friends()
        leader = self.host or not friends
        lead = next((f for f in friends if f["host"]), friends[0]) if friends and not leader else None
        locks = [l for l in s["locks"] if not l["open"]]
        free = lambda what, p: self.away.get((what, round(p[0]), round(p[-1])), 0) < now
        if me["carries"] // 1000 == KEY and locks:
            l = min(locks, key=lambda l: gap(l["at"], at) + 2000 * (l["n"] not in KEYHOLES.get(s["scene"], (l["n"],))) + 5000 * (self.away.get(("lock", l["n"]), 0) > now))
            self.say("brings a key to gate", l["n"])
            if gap(l["at"], at) < 14:
                self.begin("open", self.take("lock", l["at"]))
                return 0
            return self.walk(l["at"], 8)
        # what lies around
        loot = [i for i in s["items"] if i["kind"] not in (10, 12, 13, 14, 26) and i["mode"] == 300 and i["state"] == 0 and gap(i["at"], at) < 70 and abs(i["at"][1] - at[1]) < 12 and free("loot", i["at"])
                and not [f for f in friends if gap(f["at"], i["at"]) < gap(at, i["at"])]
                and (not friends or not s.get("chalice") or s["circle"] < 10 or gap(i["at"], s["chalice"]["at"]) < 0.85 * s["circle"])
                and (not lead or gap(i["at"], lead["at"]) < 60)]       # two who pull to opposite edges of the circle keep the moogle between them, and nobody gets on
        if loot and not me["carries"] and len(me["bag"]) < 62:
            i = min(loot, key=lambda i: gap(i["at"], at))
            self.say("picks up", i["n"])
            if gap(i["at"], at) < 11:
                self.count["looted"] += 1
                self.begin("take", self.take("loot", i["at"]))
                return 0
            return self.walk(i["at"], 4)
        if self.carry and s.get("chalice") and me["carries"] // 1000 != CHALICE and not me["carries"]:
            c = s["chalice"]["at"]
            self.say("takes the chalice")
            if gap(c, at) < 13:
                self.begin("chalice", self.take("chalice", c))
                return 0
            return self.walk(c, 8, leash=False)
        if lead and gap(lead["at"], at) > 60 and now > self.away.get("reach", 0):
            self.away["reach"] = now + 75
            self.alone = self.land.whole and not self.land.path(at, lead["at"])
            if self.alone and not self.was_alone:
                self.log("cannot reach", friend=lead["name"], theirs=[round(v) for v in lead["at"]], at=[round(v) for v in at])
            self.was_alone = self.alone
        if lead and not me["carries"]:                       # a mushroom flings only when everybody stands on it
            for m in (step[1] for step in PLAN.get(s["scene"], ()) if step[0] == "mushroom"):
                if gap(lead["at"], m) < 14 and gap(at, m) < 90 and lead["motion"].startswith("lift"):
                    self.say("joins the others on the mushroom")
                    return 0 if gap(at, m) <= 7 else self.walk(m, 6, leash=False) if self.land.path(at, m) else self.steer(m)
        if self.alone:                                       # a gate between us: go on by myself until there is a way
            lead, leader = None, True
        if leader and friends and s.get("chalice") and not self.alone:     # nobody is left behind, but nobody waits for ever
            late = [f for f in friends if gap(f["at"], s["chalice"]["at"]) > 1.4 * s["circle"] and not f["menu"]]
            if not late:
                self.together_since = now
            elif now - self.together_since < 125:
                self.why = "waits for a friend"
                self.say("waits for", late[0]["name"])
                return 0
            elif now - self.together_since > 700:
                self.together_since = now
        if lead and self.kind != "carrier":
            return self.accompany(s, lead, locks)
        if leader or self.kind == "carrier" or not lead or gap(lead["at"], at) < 60:
            if not self.foes() and (pad := self.boss.talk(s)) is not None:
                return pad
            goal = self.way_on(s, locks, leader)
            if leader and not (goal and goal[0] != "exit" and self.offered[3] < (150 if self.hurry else 260)):       # what is near first, then the plan for this level
                if (pad := self.level.step(s)) is not None:
                    return pad
            if goal:
                what, to, near = goal
                self.say(what, *[round(v) for v in to])
                if gap(to, at) <= near + 2 and what in ("key", "chest"):
                    self.begin(what, self.take(what, to, A if what == "chest" else B))
                    return 0
                return self.walk(to, near)
        return 0

    def accompany(self, s, lead, locks):
        """Not the one who leads: what is at hand first, else beside the leader and level with them, not behind. The moogle flies to the
        middle of us all, so whoever hangs back holds the circle back, and the leader runs into its edge."""
        now, at, to = s["frame"], self.me["at"], lead["at"]
        apart = gap(to, at)
        self.theirs = [p for p in self.theirs if 0 < now - p[0] <= 12 and gap(p[1], to) < 90] + [(now, to)]
        before = self.theirs[0]
        steps = max(1, now - before[0])
        vx, vz = (to[0] - before[1][0]) / steps, (to[-1] - before[1][-1]) / steps
        speed = math.hypot(vx, vz)
        if apart < 60:
            if not self.foes() and (pad := self.boss.talk(s)) is not None:
                return pad
            goal = self.way_on(s, locks, False)
            if goal and goal[0] in ("chest", "hunt") and gap(goal[1], to) < 75 and (goal[0] == "hunt" or gap(goal[1], at) < gap(goal[1], to) + 6):
                what, there, near = goal
                self.say(what, *[round(v) for v in there])
                if what == "chest" and gap(there, at) <= near + 2:
                    self.begin(what, self.take(what, there, A))
                    return 0
                if now > self.away.get("own way", 0):
                    pad = self.walk(there, near)
                    if self.why != "circle ends":
                        return pad
                    self.away["own way"] = now + 150         # the circle does not come along: it goes where the leader goes
        self.say("goes with", lead["name"])
        if speed > 0.6:                                      # ahead by what they walk in a second, and a little to the side
            side = 9 if (at[0] - to[0]) * vz - (at[-1] - to[-1]) * vx >= 0 else -9
            for far, wide in ((25, side), (25, 0), (12, 0)):
                p = [to[0] + vx * far + vz / speed * wide, to[1], to[-1] + vz * far - vx / speed * wide]
                if self.land.clear(to, p):
                    return self.walk(p, 5)
            return self.walk(to, 10)
        if apart > 22:
            return self.walk(to, 18)
        self.why = "beside the leader, who stands"
        return 0

    def way_on(self, s, locks, leader):
        """Keys, chests and monsters that can be reached, what is near first; then the way out."""
        now, at = s["frame"], self.me["at"]
        if self.offered and self.offered[0] > now and self.offered[1]:
            what, to, near = self.offered[1]
            if what == "hunt":                               # it walks about, or is gone
                m = next((m for m in self.foes() if m["n"] == self.offered[2]), None)
                if m:
                    return what, m["at"], near
            elif gap(to, at) > 6:
                return self.offered[1]
        far = self.land.path(at, None)
        if not far:
            return None
        free = lambda what, p: self.away.get((what, round(p[0]), round(p[-1])), 0) < now
        out = []
        for i in s["items"]:
            if i["kind"] == KEY and i["mode"] not in (64, 306, 78) and not i["held"] and locks and free("key", i["at"]):
                out.append(("key", i["at"], 6, 0, -120))
        for c in s["chests"]:
            if not c["open"] and free("chest", c["at"]) and (leader or not [f for f in self.friends() if gap(f["at"], c["at"]) < gap(at, c["at"])]):
                out.append(("chest", c["at"], 12, 0, 10))
        for m in self.foes():
            out.append(("hunt", m["at"], 12, m["n"], (-60 if m["holds"] and locks else 25) + 80 * (not m.get("open", 1)) - self.boss.weight(s, m)))
        for e in s["exits"]:
            if free("exit", e["at"]) and self.level.leads_on(s, e["n"]):
                out.append(("exit", e["at"], 2, 0, 60 if not [m for m in self.foes() if m["holds"]] or not locks else 500))
        if not out and self.quiet % 5 == 0:                  # those the game does not show just now: they come back when one gets there
            asleep = [m for m in s.get("monsters", ()) if m["hp"] > 0 and not m["screen"] and (m["at"][0] or m["at"][2]) and free("asleep", m["at"])]
            for m in asleep:
                if gap(m["at"], at) < 40:                    # and yet it does not
                    self.away["asleep", round(m["at"][0]), round(m["at"][-1])] = now + 1500
                else:
                    out.append(("search", m["at"], 20, m["n"], -60 * bool(m["holds"])))
        best = None
        for what, to, near, n, extra in out:
            node = self.land.near(to)
            if node not in far:
                continue
            price = far[node] * 8 + extra
            if self.hurry and what in ("hunt", "chest") and far[node] * 8 > 110 and extra >= 0 and not s["scene"].startswith("gigas"):
                price += 1500                                # who wants to get on does not go out of their way for it
            if best is None or price < best[0]:
                best = (price, (what, to, near), n)
        if not best and self.land.walls:                     # walled myself in: some of those walls are none
            self.land.forget()
        self.offered = (now + (100 if self.land.whole else 25), best[1], best[2], best[0]) if best else (now + 25, None, 0, 0)
        return self.offered[1]
