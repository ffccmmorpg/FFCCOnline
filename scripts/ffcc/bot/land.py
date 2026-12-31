"""The ground and the way over it. The game describes squares of 8 units as they become known; what was seen whole is kept
on disk, so that a place is only explored once."""
import gzip, heapq, json, math, os, pathlib

SIDE = 8
WAYS = [(1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)]
ROOT2 = math.sqrt(2)


def gap(p, q):
    return math.hypot(p[0] - q[0], p[-1] - q[-1])


class Land:
    def __init__(self, link, keep):
        self.k, self.keep = link, pathlib.Path(keep)
        self.keep.mkdir(parents=True, exist_ok=True)
        self.key, self.turn, self.whole, self.cells, self.bad, self.serial = None, 0, False, {}, {}, -1
        self.stops, self.walls, self.known = [], 0, []
        self.look_at = 0                                     # the frame in which the ground is to be looked at again
        self.doored = None                                   # the picture in which the exits have been opened
        self.asked = 0                                       # how many ways have been worked out, for the log
        self.ahead = {}                                      # the steps from each square, once they have been asked for
        self.nowhere, self.adds = 0, False                   # since when I stand where no ground is known; a part is being added

    def _file(self):
        stage = "-" + "-".join(map(str, self.key[2])) if any(self.key[2]) else ""
        return self.keep / ("%s-%s%s.v3.json.gz" % (self.key[0].replace("/", "_"), "".join("01"[bool(o)] for o in self.key[1]), stage))

    def _walls(self):
        return self.keep / (self.key[0].replace("/", "_") + ".v3.walls.jsonl")

    def _learned(self):
        f = self._walls()
        if f.exists():
            for line in f.read_text().splitlines():
                try:
                    self.wall(*json.loads(line))
                except ValueError:                           # another bot is writing it
                    pass

    def _take(self, rows):
        cells = {}
        for x, z, y, ways in rows:
            cells.setdefault((x, z), []).append((y, ways))
        self.cells, self.ahead = cells, {}
        self.edge = {c: sum((c[0] + u, c[1] + v) not in cells for u, v in WAYS) for c in cells}

    def settled(self, place, now, stage):
        """The level's state without what runs like a clock: only what has stood still for a while counts."""
        if place != getattr(self, "where", None):
            self.where, self.slots = place, [[v, now, v, 0] for v in stage]          # now, since when, what counts, changes
        for slot, v in zip(self.slots, stage):
            if v != slot[0]:
                slot[0], slot[1], slot[3] = v, now, slot[3] + 1
            elif v != slot[2] and now - slot[1] > 30 and slot[3] < 25:
                slot[2] = v
        return tuple(0 if slot[3] >= 25 else slot[2] for slot in self.slots)

    def frame(self, s, place, gates, stage=None):
        """place: scene/map; gates: which of its gates are open; stage: the level's own state (plates, spheres and so on)"""
        key = (place, tuple(gates), self.settled(place, s["frame"], stage or ()))
        if key != self.key:
            before, self.key = self.key, key
            self.nowhere, self.adds, self.look_at = 0, False, 0
            self.bad, self.stops, self.walls, self.known = {}, [], 0, []
            f = self._file()
            self.whole = False
            if f.exists():
                self._take(json.loads(gzip.decompress(f.read_bytes())))
                self.whole = True
                self._learned()
                return
            if before and before[0] == place:
                self.look_at = s["frame"] + 150        # when the gate has swung open; the old picture is kept until then
            else:
                self.cells, self.ahead = {}, {}
            self.fresh = self.serial
        if self.whole and not self.adds and s["frame"] % 10 == 0 and s.get("me"):      # a mushroom, a lift, a fall: this part cannot be walked to from there
            me = s["me"][0]["at"]
            n = self.near(me, 2)
            if n and abs(self.cells[n[:2]][n[2]][0] - me[1]) < 14 or not s["me"][0]["free"]:
                self.nowhere = 0
            else:
                self.nowhere = self.nowhere or s["frame"]
                if s["frame"] - self.nowhere > 50:
                    self.doubt()
        if self.look_at:
            if s["frame"] < self.look_at:
                return
            self.look_at, self.fresh = 0, (self.k.ground()[1] or {}).get("serial", self.serial)
            self.k.look_again()
        if self.whole and not self.adds or s["frame"] % 10:
            return
        turn, g = self.k.ground()
        if not g or turn == self.turn or not g["place"].startswith(place.split("/")[0]):
            return
        self.turn = turn
        if g["serial"] == self.fresh:                 # still the one before the gate opened
            return
        if self.adds:
            if not g["whole"]:
                return
            self.adds = False
            rows = self._read()                          # both together: what one of them has not seen the other one has
            for x, z, y, ways in g["cells"]:
                floors = rows.setdefault((x, z), [])
                i = next((i for i, f in enumerate(floors) if abs(f[0] - y) < 8), None)
                if i is None:
                    floors.append((y, ways))
                else:
                    floors[i] = floors[i][0], floors[i][1] | ways
            g["cells"] = [[x, z, y, ways] for (x, z), floors in rows.items() for y, ways in floors]
        if g["whole"] or not self.cells or len(g["cells"]) > sum(map(len, self.cells.values())):
            self._take(g["cells"])
        if g["whole"]:
            self.whole, self.serial = True, g["serial"]
            f = self._file()
            tmp = f.with_name(f.name + ".%d" % os.getpid())
            tmp.write_bytes(gzip.compress(json.dumps(g["cells"], separators=(",", ":")).encode()))
            os.replace(tmp, f)
            self._learned()

    def doors(self, exits):
        """The edge of the place from which one leaves a level is a wall in the picture of the ground when several play, and yet
        whoever may leave walks into it. Only in here, not in what is kept on disk."""
        if self.doored is self.cells or not self.cells:
            return
        for e in [e for e in exits if e.get("at")]:
            x, z = round(e["at"][0] / SIDE), round(e["at"][-1] / SIDE)
            for c in [(x + i, z + j) for i in range(-5, 6) for j in range(-5, 6) if i * i + j * j <= 25]:
                if c in self.cells:
                    self.cells[c] = [(y, ways and ways | 0xFF) for y, ways in self.cells[c]]
        self.doored, self.ahead = self.cells, {}

    def doubt(self):
        """No way on, or no ground where I stand: look again from here and add what is new."""
        if self.whole and not self.adds:
            self.nowhere, self.adds, self.fresh = 0, True, (self.k.ground()[1] or {}).get("serial", self.serial)
            self.k.look_again()

    def _read(self):
        """The parts known so far, without the walls that were only guessed."""
        f, out = self._file(), {}
        for x, z, y, ways in json.loads(gzip.decompress(f.read_bytes())) if f.exists() else ():
            out.setdefault((x, z), []).append((y, ways))
        return out

    def near(self, p, reach=3):
        x, z = round(p[0] / SIDE), round(p[-1] / SIDE)
        best = None
        for dx in range(-reach, reach + 1):
            for dz in range(-reach, reach + 1):
                for i, (y, ways) in enumerate(self.cells.get((x + dx, z + dz), ())):
                    if not ways:
                        continue
                    d = math.hypot(p[0] - (x + dx) * SIDE, p[-1] - (z + dz) * SIDE) + (2 * max(0, abs(y - p[1]) - 5) if len(p) > 2 else 0)
                    if best is None or d < best[0]:
                        best = (d, (x + dx, z + dz, i))
        return best and best[1]

    def _steps(self, n):
        """Where one gets from this square, and what each step costs."""
        y, ways = self.cells[n[:2]][n[2]]
        out = []
        for w, (dx, dz) in enumerate(WAYS):
            m = (n[0] + dx, n[1] + dz)
            floors = self.cells.get(m)
            if not ways >> w & 1 or not floors:
                continue
            i = 0 if len(floors) == 1 else min(range(len(floors)), key=lambda i: abs(floors[i][0] - y))
            if abs(floors[i][0] - y) <= 16:
                out.append((m + (i,), (ROOT2 if dx and dz else 1) * (1 + 0.2 * self.edge[m]) + (9 if ways >> w & 0x100 else 0)))
        return out

    def path(self, a, b, shun=()):
        """Points from a to b; without b the distance to everywhere. shun: [(place, radius, cost)]"""
        self.asked += 1
        start, end = self.near(a), self.near(b) if b else None
        if not start or (b and not end):
            return None
        heap, cost, back = [(0, 0, start)], {start: 0}, {}
        done, ahead, bad = set(), self.ahead, self.bad
        dear = {}                                            # what the shunned places cost, square by square
        for q, r, extra in shun:
            n, qx, qz = int(r / SIDE) + 1, round(q[0] / SIDE), round(q[-1] / SIDE)
            for x in range(qx - n, qx + n + 1):
                for z in range(qz - n, qz + n + 1):
                    if math.hypot(x * SIDE - q[0], z * SIDE - q[-1]) < r:
                        dear[x, z] = dear.get((x, z), 0) + extra
        while heap:
            _, c, n = heapq.heappop(heap)
            if n in done:
                continue
            done.add(n)
            if n == end:
                break
            steps = ahead.get(n)
            if steps is None:
                steps = ahead[n] = self._steps(n)
            for m, step in steps:
                if m in done:
                    continue
                k = c + step
                if bad or dear:
                    k += bad.get(m[:2], 0) + dear.get(m[:2], 0)
                if k < cost.get(m, 1e9):
                    cost[m] = k
                    back[m] = n
                    heapq.heappush(heap, (k + (math.hypot(m[0] - end[0], m[1] - end[1]) if end else 0), k, m))
        if not b:
            return cost
        if end not in done:
            return None
        out = [end]
        while out[-1] != start:
            out.append(back[out[-1]])
        return [(x * SIDE, self.cells[(x, z)][i][0], z * SIDE) for x, z, i in reversed(out)]

    def clear(self, a, b):
        """No wall between two places that are near each other: straight on over the squares."""
        n = self.near(a, 1)
        d = gap(a, b)
        if not n:
            return False
        for t in range(1, int(d / SIDE) + 1):
            q = (a[0] + (b[0] - a[0]) * t * SIDE / d, a[-1] + (b[-1] - a[-1]) * t * SIDE / d)
            m = (round(q[0] / SIDE), round(q[1] / SIDE))
            if m == n[:2]:
                continue
            way = (max(-1, min(1, m[0] - n[0])), max(-1, min(1, m[1] - n[1])))
            y, ways = self.cells[n[:2]][n[2]]
            floors = self.cells.get(m)
            if not floors or not ways >> WAYS.index(way) & 1 or ways >> WAYS.index(way) & 0x100:
                return False
            n = m + (min(range(len(floors)), key=lambda i: abs(floors[i][0] - y)),)
        return True

    def blocked(self, p, to, locks=(), alone=True):
        """We stood still at p on the way to `to`. That costs more from now on; the second time, or at a closed gate, it is a
        wall that the picture of the ground does not show. locks: closed ones; alone: nobody stands there who will walk on."""
        d = gap(p, to) or 1
        ux, uz = (to[0] - p[0]) / d, (to[-1] - p[-1]) / d
        for t in (1, 2):
            c = (round((p[0] + ux * SIDE * t) / SIDE), round((p[-1] + uz * SIDE * t) / SIDE))
            self.bad[c] = self.bad.get(c, 0) + 20
        lock = next((l for l in locks if gap(l["at"], p) < 60), None)
        again = [q for q in self.stops if gap(q, p) < 7]
        self.stops.append(p)
        if self.whole and (lock or again and alone or len(again) > 2):
            if abs(ux) > abs(uz):                            # gates and most walls stand along one of the two axes
                ux, uz = math.copysign(1, ux), 0
            else:
                ux, uz = 0, math.copysign(1, uz)
            wall = ((round(p[0] + ux * 5, 1), round(p[-1] + uz * 5, 1)), (ux, uz), 64 if lock else 12)
            same = [w for w in self.known if (abs(w[1][0]) > 0) == (abs(ux) > 0) and abs((w[0][0] - p[0]) * ux + (w[0][1] - p[-1]) * uz) < 9 and gap(w[0], p) < w[2] + 16]
            if same and not lock:                            # a ledge, a ditch: it goes on to both sides
                wall = (wall[0], wall[1], min(96, 1.6 * max(w[2] for w in same)))
            self.wall(*wall)
            if not lock:                                     # a gate opens some day, a wall is there in every run
                with open(self._walls(), "a") as f:
                    f.write(json.dumps(wall) + "\n")
            return "gate" if lock else "wall"

    def wall(self, at, way, half):
        """Nothing goes through a line across `way` that reaches `half` to both sides."""
        if half != 64:                                       # 64: a gate
            self.known.append((at, way, half))
        side = lambda c: (c[0] * SIDE - at[0]) * way[0] + (c[1] * SIDE - at[1]) * way[1] > 0
        reach = lambda c: abs((c[0] * SIDE - at[0]) * way[1]) + abs((c[1] * SIDE - at[1]) * way[0]) <= half
        r = int(half / SIDE) + 2
        x, z = round(at[0] / SIDE), round(at[1] / SIDE)
        for c in [(x + i, z + j) for i in range(-r, r + 1) for j in range(-r, r + 1)]:
            if c in self.cells:
                off = 0
                for w, (dx, dz) in enumerate(WAYS):
                    m = (c[0] + dx, c[1] + dz)
                    if side(c) != side(m) and (reach(c) or reach(m)):
                        off |= 1 << w
                if off:
                    self.cells[c] = [(y, ways & ~off) for y, ways in self.cells[c]]
        self.walls += 1
        self.ahead = {}

    def forget(self):
        """The walls that were only guessed: gone, the picture is read again."""
        if self.key:
            self._walls().unlink(missing_ok=True)
        self.key = None
