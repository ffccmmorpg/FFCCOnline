"""What a run can be told to wait for: --until "won:mine_0", "place:weapon_0", "scene:river_1", "year:2+saved" ...

  <scene> or scene:<scene>   the first PC is in this scene
  done                       a level (or a boss) is over and the caravan is back on the map
  place:<scene>              the caravan stands on the map beside this place; the bot drives there as soon as there is a way
  reach:<scene>              the caravan is on the map and there is a way to this place now
  won:<level>                this level has been won at least once (its first scene, for example gob_0)
  wins:<n>  drops:<n>  year:<n>  gil:<n>  hearts:<n>
  item:<number>              somebody on the first PC has this item
  saved                      the bot has saved since everything else in the goal came true (alone: since the run began)
Several with + between them: all at once. What cannot be written like this: a run without --until, and --off at the right moment."""
import re

from world import LEVELS, NODES, World

LISTED = {NODES[n]["scene"]: k for n, k in LEVELS.items()}
KINDS = ("scene", "place", "reach", "won", "wins", "drops", "year", "gil", "hearts", "item", "saved", "done")


def known(scene):
    """Is this what a scene is called? A typing mistake shall not cost a whole run."""
    return scene == "world" or re.fullmatch(r"[a-z]+(_[a-z]+)?_\d", scene) is not None


class Goal:
    def __init__(self, text):
        self.text, self.parts, self.stored, self.level, self.done_with = text, [], None, False, False
        for part in filter(None, text.split("+")):
            kind, _, value = part.partition(":")
            if kind not in KINDS:
                kind, value = "scene", part
            if kind == "scene" and not known(value):
                raise SystemExit("what is %s? Scenes are called river_0, weapon_0, world; goals: %s" % (part, " ".join(KINDS)))
            if kind in ("place", "reach") and not any(n["scene"] == value for n in NODES.values()):
                raise SystemExit("no such place on the map: %s. There are %s" % (value, " ".join(sorted({n["scene"] for n in NODES.values() if n["scene"]}))))
            if kind == "won" and value not in LISTED:
                raise SystemExit("no such level: %s. There are %s" % (value, " ".join(LISTED)))
            if kind in ("wins", "drops", "year", "gil", "hearts", "item"):
                value = int(value)
            self.parts.append((kind, value))

    @property
    def place(self):
        """Where the bot shall drive for this, if anywhere."""
        return next((v for k, v in self.parts if k == "place"), None)

    def look(self, s):
        """True once all of it holds."""
        if s.get("me") and s.get("shown", 0) & 1 and s["scene"] != "world":
            self.level = True
        if s.get("caravan"):
            stored = s["caravan"].get("stored", 0)
            if self.stored is None and s.get("scene") and all(self.holds(k, v, s) for k, v in self.parts if k != "saved"):
                self.stored = stored
        return bool(self.parts) and bool(s.get("scene")) and all(self.holds(k, v, s) for k, v in self.parts)

    def holds(self, kind, v, s):
        j = s.get("journey") or {}
        me = s["me"][0] if s.get("me") else {}
        if kind == "scene":
            return s["scene"] == v and (self.level or v not in ("world",))
        if kind == "done":
            return self.level and s["scene"] == "world"
        if kind == "saved":
            return self.stored is not None and s["caravan"].get("stored", 0) > self.stored
        if kind == "gil":
            return me.get("gil", 0) >= v
        if kind == "hearts":
            return me.get("full", 0) >= 2 * v
        if kind == "item":
            return v in me.get("bag", ())
        if s["scene"] != "world" or "myrrh" not in j:
            return False
        if kind == "place":
            return NODES.get(j["node"], {}).get("scene") == v and j["node"] == j["stop"]
        if kind == "reach":
            return World.way(s, v) is not None
        if kind == "won":
            return bool(j["won"][LISTED[v]])
        return {"wins": sum(map(bool, j["won"])), "drops": j["drops"], "year": j["year"]}[kind] >= v
