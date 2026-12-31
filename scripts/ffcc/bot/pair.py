"""py pair.py <run> ...: how well two players keep together, from their track.jsonl. How far apart they are, how long the second stands
after the first has set off, how long the first stands and waits, how fast each gets on."""
import bisect, collections, json, math, statistics, sys

import games


def rows(run, pc):
    f = games.RUNS / run / pc / "track.jsonl"
    return [json.loads(x) for x in open(f) if x.endswith("]\n")] if f.exists() else []


def moving(r, i):
    return i + 1 < len(r) and r[i + 1][1] == r[i][1] and math.dist(r[i][2], r[i + 1][2]) > 1.5


def main():
    for run in sys.argv[1:]:
        a, b = rows(run, "a"), rows(run, "b")
        if not a or not b:
            continue
        lead, other = (a, b) if sum(r[11] for r in a) >= sum(r[11] for r in b) else (b, a)
        # each PC counts its own frames: the shift between them is the one under which both are in the same scenes, found by time of writing
        stamps = [r[12] for r in other] if len(other[0]) > 12 else None
        if not stamps:
            print("==", run, "has no times: recorded by an older version")
            continue
        apart, lag, waits, since = [], [], collections.Counter(), None
        for i, r in enumerate(lead):
            j = bisect.bisect_left(stamps, r[12])
            if j >= len(other) or other[j][1] != r[1] or not r[10] or not other[j][10]:
                since = None
                continue
            o = other[j]
            apart.append(math.dist((r[2][0], r[2][2]), (o[2][0], o[2][2])))
            if not moving(lead, i):
                waits[r[4] and "acts" or r[5] or "stands"] += 1
                since = None
            elif since is None and i and not moving(lead, i - 1):
                since = None if moving(other, j) else r[0]
            if since is not None and moving(other, j):
                lag.append(r[0] - since)
                since = None
        n = len(apart) or 1
        print("== %s: together in play for %d s; apart: median %d, one tenth of the time over %d" % (run, n / 5, statistics.median(apart or [0]), sorted(apart or [0])[int(.9 * n)]))
        print("   the second sets off %.1f s after the first (median of %d; worst %.1f s)" % (statistics.median(lag or [0]) / 25, len(lag), max(lag or [0]) / 25))
        print("   the first stands %.0f%% of the time: %s" % (100 * sum(waits.values()) / n, ", ".join("%s %.0f%%" % (k, 100 * v / n) for k, v in waits.most_common(5))))


if __name__ == "__main__":
    main()
