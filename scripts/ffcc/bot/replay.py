"""py replay.py [run ...]: feeds what games have said in earlier runs to a player, a probe, the goals, the watcher's lines and the
evidence, without any game. It plays nothing and proves nothing about play: it finds the crash that would end a real run after ten
minutes. Without names: the newest twelve runs."""
import json, sys, traceback

import evidence, games, goals
from land import Land
from player import Player
from probe import Probe


class Tape:
    """In the place of Link: a game that says what was said before, and does not feel the keys."""
    def __init__(self, book):
        self.s, self.held, self.kept, self.joint, self.pressed = {}, 0, book, (book or {}).get("joint", []), []

    def book(self):
        return self.kept

    def read(self):
        return self.s

    def frame(self):
        self.s = dict(self.s, frame=self.s["frame"] + 1)
        return self.s

    def ground(self):
        return 0, None

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return lambda *a, **k: None


def main():
    names = sys.argv[1:] or [d.name for d in sorted(games.RUNS.iterdir(), key=lambda d: -d.stat().st_mtime) if (d / "states.jsonl").exists()][:12]
    bad, looked = {}, 0
    for name in names:
        rows = [json.loads(x) for x in open(games.RUNS / name / "states.jsonl") if x.strip().endswith("}")]
        for pc in sorted({p for r in rows for p in r["pcs"]}):
            for wrapped in (False, True):
                k = Tape(None)
                p = Player(k, Land(k, str(games.RUNS / "ground")), lambda *a, **m: None, "fighter", 1, False, {}, lambda: True, True, lambda: True)
                q = Probe(p) if wrapped else p
                wishes = [goals.Goal(t) for t in ("wins:1+saved", "place:weapon_0", "reach:castle_0", "won:mine_0", "gil:100", "hearts:5", "item:300", "done")]
                for r in rows:
                    s = r["pcs"].get(pc)
                    if not s or not s.get("scene") or "caravan" not in s:
                        continue
                    looked += 1
                    k.s = s
                    try:
                        list(evidence.short(r))
                        for g in wishes:
                            g.look(s)
                        if s["online"]:
                            for _ in range(3):
                                q.frame(k.frame())
                    except Exception as e:
                        where = traceback.extract_tb(e.__traceback__)[-1]
                        bad.setdefault("%s:%d %s: %s" % (where.filename.split("\\")[-1], where.lineno, type(e).__name__, e), "%s %s picture %d" % (name, pc, r["shot"]))
                        p.act = p.act_name = None
    for what, where in bad.items():
        print(what, "  first at", where)
    print("%d states of %d runs, %d kinds of crash" % (looked, len(names), len(bad)))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
