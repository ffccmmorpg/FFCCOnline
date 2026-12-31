"""The way across the world map. A plan like a player's: go where there is myrrh this year, first where nobody has been yet; a miasma
stream lets only the right element through, and once a level has been won its hot spots can be used from the map.
Only the host drives; directions are held while the caravan stands at a place."""
import heapq

from gear import PASS
from link import *

U, D, L_, R_ = UP, DOWN, LEFT, RIGHT
FIRE, WATER, WIND, EARTH, ANY = 1, 2, 4, 8, 16
LEVELS = {2: 0, 7: 1, 16: 2, 17: 3, 23: 4, 26: 5, 46: 7, 43: 8, 33: 9, 81: 10, 52: 11, 54: 12, 63: 13}      # place on the map: number of the level
SPOTS = {2: (WATER, WIND), 7: (FIRE, EARTH), 23: (WIND, EARTH), 26: (FIRE, WATER), 17: (WATER,), 16: (FIRE,), 43: (WIND,), 81: (EARTH,)}
STREAMS = {(5, 10): 0, (15, 20): 1, (25, 30): 2, (45, 50): 3, (56, 60): None}                      # None: only the unknown element
EASY = [2, 17, 16, 7, 23, 26, 43, 46, 33, 52, 54, 81, 63]    # who is new begins with these
NODES = {
    0:  dict(at=(229.09, 474.06), scene='village_0', to={1: U}),
    1:  dict(at=(137.02, 471.38), scene=None, to={3: L_, 0: D, 2: R_}),
    2:  dict(at=(122.11, 449.19), scene='river_0', to={1: D}),
    3:  dict(at=(-15.97, 452.09), scene=None, to={4: R_|U, 1: D, 6: L_}),  # year 1: 4 is skipped, arrives at 5
    4:  dict(at=(-42.54, 348.72), scene=None, to={5: U, 3: D, 7: R_}),  # only a stop from year 2
    5:  dict(at=(-101.90, 341.50), scene='stream_0', to={4: R_|D}),  # entrance 0; year 1: arrives at 3; walk through -> 10
    6:  dict(at=(-26.91, 477.81), scene='port_1', to={3: R_}),
    7:  dict(at=(13.05, 213.17), scene='gob_0', to={4: D|L_}),
    10: dict(at=(-424.89, 258.27), scene='stream_0', to={11: U|L_}),  # entrance 1; walk through -> 5
    11: dict(at=(-487.62, 253.12), scene=None, to={12: U, 10: R_|D, 17: L_}),
    12: dict(at=(-550.19, 190.70), scene='weapon_0', to={11: D, 14: R_|U, 13: L_}),  # entrance 0
    13: dict(at=(-657.90, 239.05), scene='port_0', to={19: R_}),  # entrance 0; port_2 while eventWork[1]==5; cross -> 40
    14: dict(at=(-616.25, -65.80), scene=None, to={18: D, 16: R_, 15: L_}),
    15: dict(at=(-702.31, -37.18), scene='stream_0', to={14: D|R_}),  # entrance 0; walk through -> 20
    16: dict(at=(-600.88, -92.52), scene='mine_0', to={14: L_}),
    17: dict(at=(-513.25, 308.16), scene='kinoko_0', to={11: R_}),
    18: dict(at=(-584.94, 59.22), scene='weapon_0', to={14: R_|U, 11: D, 13: L_}),  # entrance 1
    19: dict(at=(-623.39, 165.62), scene='weapon_0', to={13: L_, 11: D, 14: R_}),  # entrance 2
    20: dict(at=(-737.06, -368.03), scene='stream_0', to={21: U}),  # entrance 1; walk through -> 15
    21: dict(at=(-751.12, -406.41), scene=None, to={22: U, 20: D, 23: R_, 24: L_}),
    22: dict(at=(-732.81, -455.34), scene='castle_0', to={21: D}),  # castle_1 when eventWork[30]==80
    23: dict(at=(-629.38, -586.94), scene='ruin_0', to={21: D|L_}),
    24: dict(at=(-793.94, -365.81), scene=None, to={26: D, 21: R_, 25: L_}),
    25: dict(at=(-798.99, -356.72), scene='stream_0', to={24: R_}),  # entrance 0; walk through -> 30
    26: dict(at=(-817.12, -293.44), scene='gigas_0', to={24: U}),
    30: dict(at=(-804.20, -254.90), scene='stream_0', to={31: L_}),  # entrance 1; walk through -> 25
    31: dict(at=(-782.75, -225.66), scene=None, to={33: D, 30: R_, 32: L_}),
    32: dict(at=(-694.31, -190.64), scene='magic_0', to={31: R_}),
    33: dict(at=(-863.79, -84.25), scene='water_0', to={31: U}),
    40: dict(at=(-680.77, 454.25), scene='port_0', to={41: L_|D}),  # entrance 1; port_2 while eventWork[1]==5; cross -> 13
    41: dict(at=(-668.31, 498.75), scene=None, to={42: U, 43: D, 40: R_, 44: L_}),
    42: dict(at=(-731.12, 429.94), scene='farm_0', to={41: D}),
    43: dict(at=(-566.90, 619.20), scene='cave_0', to={41: R_|U}),
    44: dict(at=(-720.50, 497.88), scene=None, to={46: U, 41: R_, 45: D}),  # LEFT only counts together with UP (46) or DOWN (45)
    45: dict(at=(-667.75, 566.50), scene='stream_0', to={44: R_|U}),  # entrance 0; walk through -> 50
    46: dict(at=(-744.75, 462.69), scene='fort_0', to={44: R_|D}),
    50: dict(at=(-557.19, 613.12), scene='stream_0', to={51: L_}),  # entrance 1; walk through -> 45
    51: dict(at=(-532.19, 620.00), scene=None, to={53: U, 50: R_, 52: D|L_}),
    52: dict(at=(-443.06, 683.12), scene='swamp_0', to={51: U|R_}),
    53: dict(at=(-431.91, 526.25), scene=None, to={54: U, 51: R_, 56: L_}),
    54: dict(at=(-443.81, 485.28), scene='city_0', to={53: D}),
    56: dict(at=(-119.43, 421.87), scene='stream_1', to={53: D}),  # entrance 0, needs element 16; walk through -> 60
    60: dict(at=(-11.58, 44.70), scene='stream_1', to={61: U|L_}),  # entrance 1; walk through -> 56
    61: dict(at=(63.58, 8.87), scene=None, to={63: U, 60: R_|D, 62: L_}),
    62: dict(at=(179.51, 70.94), scene='magmell_0', to={61: R_}),
    63: dict(at=(33.93, -200.25), scene='meteo_0', to={61: D|L_}),
    80: dict(at=(832.31, -47.75), scene='thief_0', to={81: U|R_}),  # entrance 1; reached by ship only
    81: dict(at=(808.31, 48.53), scene='desert_0', to={80: D|L_}),
}


class World:
    def __init__(self, player):
        self.p, self.plan, self.asked, self.still, self.said = player, None, 0, (None, 0), None
        self.aim = None                                      # a place somebody wants to be brought to
        self.kept, self.keeping = None, 0                    # what had been reached at the last saving; frame at which this one began

    def route(self, s):
        """The cheapest way to a place with myrrh, as steps: ("go", place), ("element", which), ("enter", place)."""
        j = s["journey"]
        best, steps = World.search(s, {n for n, k in LEVELS.items() if j["myrrh"][k] >= 100}, lambda n: 6 * EASY.index(n) + 25 * bool(j["won"][LEVELS[n]]))
        return None if best is None else steps + [("enter", best)]

    @staticmethod
    def way(s, scene):
        """How to get beside this place: steps, none when the caravan stands there, None when there is no way yet."""
        return World.search(s, {n for n, k in NODES.items() if k["scene"] == scene}, lambda n: 0)[1]

    @staticmethod
    def search(s, goal, price_of):
        j = s["journey"]
        start = (j["node"], s["element"])
        heap, back, done = [(0, start)], {start: None}, set()
        cost, best = {start: 0}, None
        while heap:
            c, at = heapq.heappop(heap)
            if at in done:
                continue
            done.add(at)
            node, element = at
            if node in goal:
                price = c + price_of(node)
                if best is None or price < best[0]:
                    best = (price, at)
            ways = [(1, (n, element), ("go", n)) for n in World.roads(j, node)]
            if node in SPOTS and j["won"][LEVELS[node]]:
                ways += [(2, (node, e), ("element", e)) for e in SPOTS[node] if e != element]
            for (a, b), k in STREAMS.items():
                if node in (a, b) and (element == ANY or k is not None and j["streams"][k] == element):
                    ways.append((4, (b if node == a else a, element), ("enter", node)))
            for more, to, how in ways:
                if c + more < cost.get(to, 1e9):
                    cost[to], back[to] = c + more, (at, how)
                    heapq.heappush(heap, (c + more, to))
        if not best:
            return None, None
        steps, at = [], best[1]
        while back[at]:
            at, how = back[at]
            steps.append(how)
        return best[1][0], steps[::-1]

    @staticmethod
    def roads(j, node):
        """In the first year the road to the Goblin Wall does not exist yet: 3 and 5 are neighbours."""
        to = NODES.get(node, {}).get("to", {})
        if j["year"] <= 1 and node in (3, 5):
            to = {{4: 8 - node}.get(n, n): b for n, b in to.items()}
        return to

    def save(self, s, j):
        """After every level won, and after shopping: B, on the wheel to the right as far as Save Game, yes to every question."""
        reached = (j["year"], j["drops"], tuple(j["won"]), self.p.smith.forged)
        if self.kept is None:
            self.kept = reached                              # as the journey begins, or as it was saved
        if self.keeping and s["frame"] - self.asked > 200:   # somewhere else in between: begin anew
            self.keeping = 0
        self.asked = s["frame"]
        page, mode = s.get("page"), (s.get("page") or [0] * 20)[14]
        if reached == self.kept:
            return self.p.tap(s, B, 20) if mode in (0, 1, 2) and page and page[8] == 2 else None
        if not self.keeping:
            self.keeping, self.before = s["frame"], s["caravan"].get("stored", 0)
            self.p.log("saves", reached=str(reached))
        if s["caravan"].get("stored", 0) > self.before or s["frame"] - self.keeping > 4000:
            self.p.log("saved" if s["caravan"].get("stored", 0) > self.before else "could not save", took=s["frame"] - self.keeping)
            self.kept, self.keeping = reached, 0
            return 0
        if mode == 4:
            return self.p.tap(s, B, 20)
        if page[8] != 2 or mode not in (0, 1, 2):
            return 0
        row, step = page[19], page[11]
        if mode == 1:                                        # that is the diary
            return self.p.tap(s, B, 20)
        if mode == 0:                                        # the wheel: 0 set out, 1 diary, 4 save; right is one back
            return self.p.tap(s, A if row == 4 else RIGHT if row in (0, 1) else LEFT, 24)
        if step == 18 and row:                               # "Saving here will overwrite previous data": it stands on no
            return self.p.tap(s, LEFT, 16)
        return self.p.tap(s, A, 16)

    def frame(self, s):
        """The buttons on the map, or None: just read what is there."""
        j = s.get("journey") or {}
        if self.kept is None and "myrrh" in j:               # where the journey stands as it begins, also on a PC that is not the host's (yet)
            self.kept = (j["year"], j["drops"], tuple(j["won"]), self.p.smith.forged)
        company = s.get("friends") or [m for m in s["caravan"]["members"] if m["online"] and not m["me"]]      # friends show on the map a moment later only
        if not s["caravan"]["host"] and company or "myrrh" not in j or j["node"] not in NODES:
            return None
        waiting = [w for w in s["windows"] if w["waits"] == 3]
        if waiting and waiting[0]["choices"] >= 3 and self.plan and j["node"] in SPOTS:
            w, spots = waiting[0], SPOTS[j["node"]]          # its elements, enter, nothing
            what, which = self.plan[0]
            row = spots.index(which) if what == "element" and which in spots else len(spots)
            return self.p.tap(s, A if w["choice"] == row else DOWN if row > w["choice"] else UP, 12)
        if any(w["waits"] for w in s["windows"]):
            return self.p.tap(s, A, 12)
        at = (j["node"], round(j["x"]), round(j["z"]))
        if at != self.still[0]:
            self.still = (at, s["frame"])
        rest = s["frame"] - self.still[1]
        if rest < 12:                                        # it drives, or has just arrived
            return 0
        if (pad := self.save(s, j)) is not None:
            return pad
        aim = self.aim or (PASS if NODES[j["node"]]["scene"] != PASS and self.p.smith.trip(j["year"]) else None)
        self.plan = World.way(s, aim) if aim else None
        if not self.aim and NODES[j["node"]]["scene"] == PASS and self.p.smith.trip(j["year"]):
            self.plan = [("enter", j["node"])]
        if self.plan == []:
            return 0                                         # there, and that was all that was wanted
        self.plan = self.plan or self.route(s)
        if not self.plan:
            return None
        if self.said != (j["node"], self.plan):
            self.said = (j["node"], self.plan)
            self.p.log("map", node=j["node"], plan=self.plan, year=j["year"], drops=j["drops"], element=s["element"], myrrh=j["myrrh"])
        if rest % 100 > 80:                                  # nothing moves: the caravan's own menu is open
            return self.p.tap(s, B, 20)
        what, which = self.plan[0]
        if what == "go":
            bits = self.roads(j, j["node"])[which]
            return next(b for b in (UP, DOWN, LEFT, RIGHT) if bits & b)
        return self.p.tap(s, A, 30)
