"""Getting stronger the way a player does: a sensible prize after each level, and a trip to the two smiths and the merchant of
Marr's Pass once something better can be made from what has been found and earned. Nothing is given to anybody: the money,
the designs and the materials all come from playing. Where the numbers are from: notes/gear.md."""
from land import gap
from link import *

PASS, CHOOSING = "weapon_0", 4                     # the choice is on (BonusMenuState)
SMITH, ARMOURER, MERCHANT = "weapon smith", "armour smith", "merchant"
WHERE = {SMITH: ((118, 0, -94), (128.1, 0, -104.4)), ARMOURER: ((-236, 0, -4), (-235.8, 0, -16.1)), MERCHANT: ((78, 0, -20), (78.7, 0, -7.8))}      # where one stands, where they are
OUT = (-35, 0, 368)
WEAPONS, ARMOUR, PIECES = range(401, 412), (412, 413, 414), (426, 427, 435, 436, 437, 443, 444, 445, 452, 453, 454)
SOLD = {402, 413, 414, 427, 436, 437, 444, 445, 453, 454}            # designs of the merchant, who is there in odd years only
GOODS = ("bronze", "iron", "mythril", "bronze shard", "iron shard", "alloy")
RINGS, HEARTS, COMMANDS = {226: 60, 227: 50, 223: 30, 224: 30, 225: 30}, range(228, 232), range(219, 223)
STRENGTH = {**dict.fromkeys((159, 160, 161, 162, 163, 175, 176, 177, 178), 1), **dict.fromkeys((164, 165, 166, 167, 168, 179), 2), 169: 3, 170: 3, 171: 3, 180: 3, 181: 3, 172: 4, 173: 5, 174: 5}
MAGIC = {**dict.fromkeys((182, 183, 184, 185, 193, 194, 195, 196, 197), 1), **dict.fromkeys((186, 187, 188, 198, 199), 3), 189: 5, 190: 5, 200: 5, 201: 5, 191: 7, 202: 7, 203: 9, 192: 10}
DEFENCE = {**dict.fromkeys((207, 208, 209, 210), 1), **dict.fromkeys((204, 211, 212, 213, 217, 218), 2), 205: 3, 214: 3, 206: 4, 215: 4, 216: 5}


class Gear:
    def __init__(self, player):
        self.phase = None, 0                                 # of the ring with the prizes, and since when
        self.p, self.book, self.names = player, None, {}
        self.failed, self.since, self.wants, self.told, self.asks = set(), 0, None, None, {}
        self.trips = True                                    # may the caravan make a detour for it?
        self.me, self.forged = None, 0                       # as last seen; how often something else has been put on

    def ready(self):
        if self.book is None and (b := self.p.k.book()):
            self.book = {r[0]: r for r in b["items"]}
            self.names = {r[5].lower(): r[0] for r in b["items"]}
        return self.book is not None

    def price(self, i):
        return self.book[i][7]

    # ---- the prize after a level
    def prize(self, s):
        r, me = s.get("ring"), self.p.me
        if r and r["phase"] != self.phase[0]:
            self.phase = r["phase"], s["frame"]
            self.asks.pop("ring", 0), self.asks.pop("mine", 0)
            self.p.log("ring", phase=r["phase"], items=r["items"])
        if not r or not me or r["phase"] != CHOOSING:
            opens = r and any(i > 0 for i in r["items"]) and s["frame"] - self.phase[1] < 250      # it unfolds: an A now would take whatever the pointer stands on
            return 0 if opens else self.p.tap(s, A, 14)
        if s["frame"] - self.phase[1] < 12:
            return 0
        open_ = [i for i in range(8) if not (r["taken"] | r["missing"]) >> i & 1 and r["items"][i] > 0 and r["items"][i] not in me.get("artifacts", ())]
        if not open_ and any(r["items"][i] > 0 and not r["taken"] >> i & 1 for i in range(8)):
            t = s["frame"] % 160                             # I have all of them already, and nothing is given twice: B "Cancel item selection?", Yes
            if self.told != ("prize", None):
                self.told = ("prize", None)
                self.p.log("gear", chooses=None, among=[self.book[i][5] for i in r["items"] if i in (self.book or {})])
            return B if t < 3 else LEFT if 50 <= t < 53 else A if 90 <= t < 93 else 0
        if not open_ or s["frame"] - self.asks.get("ring", s["frame"]) > 700:
            return self.p.tap(s, A, 14)                      # something is not as thought: any prize is better than none
        self.asks.setdefault("ring", s["frame"])
        if r["turn"]:                                        # a friend chooses
            self.asks["ring"] = s["frame"]
            return 0
        if "mine" in self.asks and r["taken"] >> self.asks["mine"] & 1 and s["frame"] - self.asks["pressed"] < 150:
            return 0                                         # that was mine; or somebody was quicker: then it is still my turn after a while
        best = max(open_, key=lambda i: self.likes(r["items"][i], me))
        if self.told != ("prize", best):
            self.told = ("prize", best)
            self.p.log("gear", chooses=self.ready() and self.book[r["items"][best]][5], among=[self.book[i][5] for i in r["items"] if i in (self.book or {})])
        if r["pointer"] == best:
            self.asks["mine"], self.asks["pressed"] = best, s["frame"]
            return self.p.tap(s, A, 14)
        return self.p.tap(s, UP if (best - r["pointer"]) % 8 <= 4 else DOWN, 8)      # up is one on, down one back

    def likes(self, i, me):
        yuke = me["tribe"] & 3 == 2
        return (RINGS.get(i, 0) or (45 if i in HEARTS else 0) or (12 if i in COMMANDS else 0) or STRENGTH.get(i, 0) * 14 or DEFENCE.get(i, 0) * 11 or MAGIC.get(i, 0) * (13 if yuke else 3)
                or (9 if i in (401, 402, 413) else 5))

    # ---- what could be made
    def best(self, me, year):
        """(design, who makes it, what it costs with everything, what is missing) of the best buy for this player, or None."""
        if not self.ready() or "slots" not in me:
            return None
        own = [i for i in me["slots"] if i > 0]
        goods = {self.names.get(g) for g in GOODS} - {None}
        out = []
        for place, designs in enumerate((WEAPONS, ARMOUR, PIECES)):
            worn = me["slots"][me["gear"][place]] if 0 <= me["gear"][place] < 64 else 0
            now = self.book[worn][6] if worn in self.book else 0
            for d in designs:
                row = self.book.get(d)
                makes = row[15 + (me["tribe"] & 3)] if row else -1
                if makes <= 0 or makes not in self.book or d in self.failed or makes in own:
                    continue
                gain = (self.book[makes][6] - now) * (1.6 if place == 0 else 1)
                missing = [] if d in own else [d]
                for m, n in zip(row[9:12], row[12:15]):
                    if m > 0 and n > 0:
                        missing += [m] * max(0, n - own.count(m))
                if gain < 2 or missing and (year % 2 == 0 or not all(m in SOLD or m in goods for m in missing)):
                    continue
                cost = row[8] + sum(self.price(m) for m in missing)
                if cost <= me["gil"]:
                    out.append((gain / (cost + 250), d, SMITH if place == 0 else ARMOURER, cost, missing))
        return max(out)[1:] if out else None

    def trip(self, year):
        """Is it worth going to Marr's Pass now? Asked on the map, about what was carried out of the last level."""
        if not self.trips or not self.me:
            return False
        what = self.best(self.me, year)
        if what and self.told != what[0]:
            self.told = what[0]
            self.p.log("gear", plan=self.book[what[0]][5], by=what[1], cost=what[2], gil=self.me["gil"], missing=[self.book[m][5] for m in what[3]])
        return bool(what)

    # ---- in the town
    def town(self, s):
        """Among the people: to whoever is needed next, then out again."""
        me, now = self.p.me, s["frame"]
        self.since = self.since or now
        what = self.best(me, s.get("year", 1)) if s["scene"] == PASS and self.trips and now - self.since < 9000 else None
        if not what and not self.p.host and self.p.friends() and now - self.since < 12000:
            self.p.say("waits for the host to be done")   # whoever walks out takes everybody along
            return 0
        if not what:
            self.p.say("leaves the town")
            return self.p.walk(OUT if s["scene"] == PASS else min((e["at"] for e in s.get("exits", ())), key=lambda q: gap(q, me["at"]), default=me["at"]), 1, leash=False)
        design, who, cost, missing = what
        who = MERCHANT if missing else who
        self.p.say("goes to the", who, design=self.book[design][5], missing=[self.book[m][5] for m in missing], gil=me["gil"])
        stand, at = WHERE[who]
        if gap(me["at"], stand) > 7 and gap(me["at"], at) > 17:
            return self.p.walk(stand, 6, leash=False)
        asked = self.asks[who] = self.asks.get(who, 0) + 1
        if asked > 14:
            self.p.log("gear", failed="does not answer", who=who, target=me["target"], talk=me["talk"], at=[round(v) for v in me["at"]])
            self.failed.add(design)
            self.asks[who] = 0
            return 0
        self.p.begin("talk", self.talk(at, A if asked % 4 else B))
        return 0

    def talk(self, at, button):
        for _ in range(14):
            if self.p.me["target"] // 1000 == 200:
                break
            yield self.p.steer(at)
        yield 0
        yield button
        yield button
        for _ in range(30):
            yield 0

    def shop(self, s):
        """The open shop or smith: choose, pay, put on, go."""
        me, x, tap = self.p.me, self.p.me["shop"], self.p.tap
        self.asks.clear()
        what = self.best(me, s.get("year", 1))
        mode, now = x["mode"], s["frame"]
        if mode != self.wants:
            self.wants, self.mode_at = mode, now
        rest = now - self.mode_at
        if rest < 5:
            return 0
        if rest > 1500:
            self.failed.add(what[0] if what else 0)
            return tap(s, B, 12)
        if mode == 1:
            row = 0 if what and what[3] else 2
            return tap(s, A if x["choice"] == row else DOWN if row > x["choice"] else UP, 12)
        if mode == 4:
            need = next((m for m in what[3] if m in x["goods"]), None) if what else None
            if need is None:
                if what and what[3]:
                    self.failed.add(what[0])                 # not in stock
                return tap(s, B, 12)
            row = x["goods"].index(need)
            if x["row"] != row:
                return tap(s, B, 12) if x["sub"] else tap(s, DOWN if row > x["row"] else UP, 10)
            if x["sub"] == 1 and x["quantity"] != 1:
                return tap(s, DOWN if x["quantity"] > 1 else UP, 10)
            if x["sub"] == 2 and x["yes"]:
                return tap(s, UP, 12)
            if self.p.tap(s, A, 14) == A and x["sub"] == 2 and rest % 5 == 0:
                self.p.log("gear", buys=self.book[need][5], gil=me["gil"])
            return tap(s, A, 14)
        if mode == 10:
            rows = [me["slots"][n] if 0 <= n < 64 else 0 for n in x["table"]]
            if not what or what[3] or what[0] not in rows:
                return tap(s, B, 12)
            row = rows.index(what[0])
            return tap(s, A if x["row"] == row else DOWN if row > x["row"] else UP, 12)
        if mode == 13:
            if x["yes"] == 0:
                return tap(s, A, 14)
            if rest < 20:
                return 0
            self.p.log("gear", failed="the smith cannot make it", design=what and self.book[what[0]][5])
            self.failed.add(what[0] if what else 0)
            return tap(s, B, 12)
        if mode == 16:
            return tap(s, A if x["yes"] == 0 else UP, 14)
        return tap(s, B, 12) if mode == 7 else 0

    def note(self, me):
        """What is worn has changed: worth a line and a picture."""
        if self.ready() and "slots" in me:
            worn = [me["slots"][g] if 0 <= g < 64 else 0 for g in me["gear"]]
            if self.p.gear and tuple(worn) != self.p.gear:
                self.forged += 1
                self.p.log("gear", wears=[self.book[i][5] for i in worn if i in self.book], might=me["might"], guard=me["guard"], gil=me["gil"])
            self.p.gear = tuple(worn)
            self.me = me
