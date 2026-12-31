"""py track.py <run> ...: how each player's time went, from <pc>/track.jsonl: walking, busy, standing with a reason, or pushing against
something without getting anywhere. The longest stands come with their place. This is what "gets stuck a lot" looks like in numbers."""
import collections, json, math, sys

import games

WAYS = 15                                                    # the four directions


def spans(rows):
    """(from, to, kind, place, goal) of what it did without a break; frames of the game."""
    out, last = [], None
    for a, b in zip(rows, rows[1:]):
        f, scene, at, held, act, why, told, state, free, hp, plays, host = a[:12]
        if not plays or b[1] != scene or b[0] - f > 40:
            last = None
            continue
        moved = math.dist(at, b[2])
        kind = ("fallen" if hp <= 0 else "walks" if moved > 1.5 else "acts: " + act if act and act != "free" else "struck or busy" if not free or state else
                "pushes in vain" if held & WAYS else "stands: " + (why or "no reason"))
        if last and last[2] == kind and math.dist(last[3], at) < 12 or last and last[2] == kind == "walks":
            last[1] = b[0]
        else:
            last = [f, b[0], kind, at, told, scene]
            out.append(last)
    return out


def main():
    for run in sys.argv[1:]:
        for pc in "abcd":
            f = games.RUNS / run / pc / "track.jsonl"
            if not f.exists():
                continue
            rows = [json.loads(x) for x in open(f) if x.endswith("]\n")]
            parts = spans(rows)
            total = sum(p[1] - p[0] for p in parts) or 1
            time = collections.Counter()
            for p in parts:
                time[p[2]] += p[1] - p[0]
            idle = sum(v for k, v in time.items() if k.startswith(("stands", "pushes")))
            print("== %s %s%s: %d s of play, %.0f%% of it standing or pushing in vain" % (run, pc, " (host)" if rows and rows[-1][11] else "", total / 25, 100 * idle / total))
            for k, v in time.most_common(9):
                print("   %5.1f%%  %s" % (100 * v / total, k))
            for p in sorted((p for p in parts if p[2].startswith(("stands", "pushes"))), key=lambda p: p[0] - p[1])[:6]:
                print("     %5.1f s  %-34s %s %s  %s  frame %d" % ((p[1] - p[0]) / 25, p[2], p[5], [round(v) for v in p[3]], p[4], p[0]))


if __name__ == "__main__":
    main()
