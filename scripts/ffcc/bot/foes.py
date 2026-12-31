"""What a good player knows about each creature: which are untouchable until Holy or Gravity has been cast, which must not
be struck with a blade, which explode, from how far each one reaches. All of it comes from the game's own table (link.book()),
so it covers every creature and colour on every disc; what a boss needs beyond that is in bosses.py."""
UNDEAD, BOMB, FLYING, ROOTED, ELECTRIC = 1, 2, 4, 8, 0x100
GRAVITY, HOLY = 10, 28                                       # states of a creature, and what a spell of that kind does
ICE, BURN, SLOW, STOP, PETRIFY, SHOCK = 0, 1, 8, 9, 2, 4
COLUMN = {36: 0, 37: 0, 105: 0, 106: 0, 107: 0, 100: 0, 1: 1, 0: 2, 4: 3, 8: 4, 9: 5, 10: 6, 28: 7, 2: 8, 6: 9, 3: 10}      # CGCharaObj::calcRegist
KEEPS, HARD = 2, 3                                           # 2: hurt, but not frozen, stunned and so on by a simple spell; 3: takes nothing at all


class Foes:
    def __init__(self):
        self.info, self.sta, self.power, self.recipes = {}, {}, {}, {}

    def read(self, book):
        if not book or not book.get("foes"):
            return
        self.info = {f["kind"]: f for f in book["foes"]}
        for i in book["items"]:
            self.sta[i[0]], self.power[i[0]] = i[3], i[6]
        for r in book["joint"]:
            if not r[6]:                                     # of two spells
                self.recipes[r[0], r[3]] = r[12]

    def of(self, m):
        return self.info.get(m["base"], {})

    def name(self, m):
        return self.of(m).get("name") or "creature %d" % m["base"]

    def flags(self, m):
        return self.of(m).get("flags", 0)

    def in_state(self, m, sta):
        return any(k == sta for k, _ in m["sta"])

    def closed(self, m):
        """The kind of spell without which nothing does more than 1 to it."""
        f = self.flags(m)
        if f & UNDEAD and not self.in_state(m, HOLY):
            return HOLY
        if f & FLYING and not self.in_state(m, GRAVITY):
            return GRAVITY
        return None

    def takes(self, m, sta):
        """0 to 1: how much of a spell or blow of this kind gets through, whether it is closed or not."""
        c = COLUMN.get(sta)
        return 1.0 if c is None else 0.0 if m["weak"][c] >= HARD else 1.0

    def opens(self, m, spell):
        """This spell would end what keeps the creature safe."""
        sta = self.sta.get(spell)
        return sta is not None and sta == self.closed(m) and m["weak"][COLUMN[sta]] < HARD

    def stuns(self, m, spell):
        """It would lie frozen, stunned or stopped for a while."""
        sta = self.sta.get(spell)
        return sta in (ICE, SHOCK, SLOW, STOP) and not self.closed(m) and m["weak"][COLUMN[sta]] == 0

    def guess(self, m, spell):
        """What a spell does, before anybody has seen it."""
        sta = self.sta.get(spell)
        if not self.takes(m, sta):
            return 0
        full = max(1.0, self.power.get(spell, 30) / 10)
        return min(1.0, full) if self.closed(m) and not self.opens(m, spell) else full

    def best_joint(self, m, first, mine):
        """Of my spells the one that makes the most of the ring that lies there: (value, my spell, what it becomes)."""
        out = [(self.guess(m, to) + 6 * self.opens(m, to) + 1.5 * self.stuns(m, to), sp, to) for sp in mine if (to := self.recipes.get((first, sp)))]
        return max(out, default=(0, None, 0))

    def electric(self, m, s):
        """Whoever strikes it is struck by it (not with the thunder element in the chalice)."""
        return self.flags(m) & ELECTRIC and not s.get("element", 0) & 4

    def reach(self, m):
        """How far its blow at close quarters goes, from the middle of its body."""
        near = [b for a, b, _ in self.of(m).get("does", ()) if a < 20 and b < 90]
        return min(near) if near else 40

    def shoots(self, m):
        """It has something for people far away, and from which distance on."""
        far = [a for a, b, p in self.of(m).get("does", ()) if b > 60 and p >= 5]
        return min(far) if far else None

    def rooted(self, m):
        return self.flags(m) & ROOTED or self.of(m).get("speed") == 0

    def deadly(self, m, me):
        """How many of its blows I can take."""
        return me["hp"] / max(1, (m["might"] - me["guard"] / 10) / 4 + 0.5)

    def notice(self, m):
        """How interesting it is to go for this one first, in steps on the way there."""
        f = self.of(m)
        far = self.shoots(m) is not None and f.get("might", 9) < 4      # mages: weak at close quarters, a nuisance from afar
        return 14 * far - 10 * bool(self.closed(m)) - 6 * bool(f.get("guard", 0) >= 12) - 25 * bool(f.get("full", 9) <= 0)
