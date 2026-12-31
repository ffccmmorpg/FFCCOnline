"""The command list, put in order through the menu like a player does: Cure always at hand; with friends the spells one by one, since
each of them can add a ring; alone an attack spell and Life side by side, which become Holy (against the undead) or Gravity
(against what flies) as soon as they lie next to each other."""
from link import *

FIRE, BLIZZARD, THUNDER, CURE, CLEAR, LIFE = 256, 257, 258, 261, 262, 263      # the stones
RINGS = {223: FIRE, 224: BLIZZARD, 225: THUNDER, 226: CURE, 227: LIFE}          # and what gives the spell for ever
HOLY, GRAVITY = 545, 532
SPELLS = (FIRE, BLIZZARD, THUNDER, CURE, CLEAR, LIFE)
FOOD = range(381, 393)


class Kit:
    def __init__(self, player):
        self.p, self.next, self.soon, self.failed = player, 0, 0, set()

    def settled(self, want, lies):
        """The same stones with as few moves as can be: what lies in a command already stays there, the rest goes where there is room.
        Not where the order counts, because two of them lie together or would."""
        if self.together(want) or len(want) > len(lies):
            return want
        out = [l if l in want and lies.index(l) == i else 0 for i, l in enumerate(lies)]
        rest = [w for w in want if w not in out]
        for i, l in sorted(enumerate(out), key=lambda p: bool(lies[p[0]])):      # the empty ones first
            if not l and rest:
                out[i] = rest.pop(0)
        while out and not out[-1]:
            out.pop()
        return want if 0 in out or self.together(out) else out

    def wants(self, s):
        """The stones for the free commands, in order; [] when it is good as it is."""
        me, lore = self.p.me, self.p.lore
        room = len(me["commands"]) - 2
        have = {RINGS.get(i, i) for i in me["bag"]} | {RINGS[i] for i in me.get("artifacts", ()) if i in RINGS}
        attack = [sp for sp in (THUNDER, BLIZZARD, FIRE) if sp in have]
        friends = bool(self.p.friends() + self.p.friends(False))
        closed = [lore.flags(m) & 5 for m in s.get("monsters", ()) if m["hp"] > 0 and lore.flags(m) & 5]
        out = [CURE] if CURE in have else []
        if attack and LIFE in have and closed and not friends and room >= 2:
            pair = [attack[0], LIFE] if closed.count(1) >= len(closed) / 2 else [LIFE, attack[0]]
            return (out if room >= 3 else []) + pair
        out = (attack[:1] + out + ([LIFE] if LIFE in have else []) if friends else out + attack[:1] + attack[1:]) + attack[1:] + ([CLEAR] if CLEAR in have else [])
        if friends and room < 3 and CURE in have and LIFE in have:
            out = [CURE, LIFE] if self.p.kind == "healer" else [CURE] + attack[:1]
        food = next((i for i in me["bag"] if i in FOOD), None)
        out = list(dict.fromkeys(out))[:room]
        return out + ([food] if food and len(out) < room else [])

    def lies(self):
        """What lies in the free commands now, stones and all, also where they have been put together."""
        me = self.p.me
        def of(ref):
            i = me["slots"][ref] if 0 <= ref < 64 else 0
            return RINGS.get(i, i)
        return [of(r) for r in me["refs"][2:]]

    def turn(self, s):
        """Time and need to open the menu? Then the hands for it, or None."""
        me, now = self.p.me, s["frame"]
        friends = self.p.friends()
        both = any(f["menu"] for f in friends) and now >= self.soon      # a friend stands in the menu anyway: the moment for mine, too
        if now < self.next and not both or "refs" not in me or me["carries"] or self.p.foes(130):
            return None
        self.next, self.soon = now + 200, now + 200
        want = self.wants(s)
        lies = self.lies()
        want = self.settled(want, lies)
        if sorted(want) == sorted(i for i in lies if i) and not self.together(want) and not self.together(lies):
            return None                                      # only in another order
        if not want or lies[:len(want)] == want or tuple(want) in self.failed:
            return None
        missing = [i for i in want if i and i not in lies]
        if friends and not both and self.p.ordered and missing and all(i in FOOD for i in missing):
            return None                                      # nobody lets the others stand for something to eat
        self.p.ordered = True
        self.next, self.soon = now + 1500, now + 700
        self.p.log("commands", have=lies, want=want)
        self.p.begin("commands", self.order(want))
        return 0

    @staticmethod
    def together(want):
        for a, b in zip(want, want[1:]):
            if a and b and {a, b} & {LIFE} and {a, b} & {FIRE, BLIZZARD, THUNDER}:
                return HOLY if b == LIFE else GRAVITY
        return 0

    def press(self, button):
        yield button
        yield button
        for _ in range(4):
            yield 0

    def order(self, want):
        yield from self.press(Y)
        for _ in range(60):
            if self.sheet() and self.sheet()["phase"] == 1:
                break
            yield 0
        began = self.p.s["frame"]
        while self.p.s["frame"] - began < 900 and (x := self.sheet()):
            lies = self.lies()
            bad = next((i for i, w in enumerate(want) if i >= len(lies) or lies[i] != w), None)
            if x["phase"] != 1:
                yield 0
            elif x["tab"] == 9:                              # the list of the pages: the commands are the first
                yield from self.press(UP if x["row"] else A)
                yield from self.p.keep(0, 4)
            elif x["tab"] != 0:
                yield from self.press(L if x["tab"] < 6 else R)
                yield from self.p.keep(0, 10)
            elif bad is None:
                break
            elif x["mode"] == 0:
                # first everything away that lies wrong, the last first; then one after the other, so that only those meet that shall
                wrong = [i for i, l in enumerate(lies) if i >= bad and l and (i >= len(want) or l != want[i])]
                row = 2 + (wrong[-1] if wrong else bad)
                while row > 2 and not self.p.me["commands"][row] and self.p.me["refs"][row] >= 0:
                    row -= 1                                 # part of what has been put together: its first one stands for all
                yield from self.press(A if x["row"] == row else DOWN if row > x["row"] else UP)
            elif x["mode"] == 1 and x["step"] == 1:
                here = x["row"] - 2
                row = 0 if 0 <= here < len(lies) and lies[here] else self.entry(want[here] if here < len(want) else 0, x)
                at = (x["top"] + x["item"]) % max(1, x["list"][0])
                yield from self.press(A if at == row else DOWN if row > at else UP)
            elif x["mode"] in (2, 3) and x["step"] == 1:
                yield from self.press(A)
            else:
                yield 0
        good = self.lies()[:len(want)] == want
        if not good:
            self.failed.add(tuple(want))
        self.p.log("commands", now=self.lies(), names=self.p.me["commands"], done=good, took=self.p.s["frame"] - began)
        for _ in range(20):
            if not self.p.me["menu"]:
                break
            yield from self.press(B)
            yield from self.p.keep(0, 8)

    def sheet(self):
        return self.p.me.get("sheet")

    def entry(self, stone, x):
        """The row of the list with this stone that lies in no command yet; 0 takes away what is there."""
        me = self.p.me
        for k, ref in enumerate(x["list"][1:], 2):
            i = me["slots"][ref] if 0 <= ref < 64 else ref - 64 + 159 if ref < 64 + 73 else 0
            if RINGS.get(i, i) == stone and ref not in me["refs"]:
                return k
        return 0
