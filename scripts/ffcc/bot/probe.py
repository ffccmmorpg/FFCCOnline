"""Tries what is not allowed: a guest at the options and at the map. What must happen, and what did, goes into bot.jsonl
as "probe" lines; "ok": false is a bug. The host tries the same, and there it has to work."""
from link import *


class Probe:
    """Around a player: once, in a quiet moment, it presses what a curious player would press."""

    def __init__(self, player):
        self.p, self.menus, self.k, self.log = player, player.menus, player.k, player.log
        self.steps, self.done, self.wait, self.count = None, set(), 0, player.count

    def __getattr__(self, name):                             # everything else is the player's
        return getattr(self.__dict__["p"], name)

    def frame(self, s):
        if self.steps:
            try:
                return next(self.steps)
            except StopIteration:
                self.steps = None
        me = s["me"][0] if s.get("me") else None
        friends = s.get("friends", ())
        quiet = me and s["online"] and s["shown"] & 1 and not s["windows"] and me["free"] and me["state"] == 0 and friends and not me["menu"]
        role = "host" if s["caravan"]["host"] else "guest"
        if quiet and s["scene"] != "world" and ("options", role) not in self.done:
            foes = [m for m in s["monsters"] if m["hp"] > 0 and abs(m["at"][0] - me["at"][0]) + abs(m["at"][2] - me["at"][2]) < 110]
            self.wait = self.wait + 1 if not foes else 0
            if self.wait > (50 if role == "guest" else 200):
                self.done.add(("options", role))
                self.p.act = None
                self.steps = self.options(role)
                return 0
        if s["scene"] == "world" and s["online"] and friends_out(s) and role == "guest" and "map" not in self.done:
            self.wait += 1
            if self.wait > 150:
                self.done.add("map")
                self.steps = self.map()
                return 0
        return self.p.frame(s)

    def tap(self, buttons, after=6):
        yield buttons
        yield buttons
        for _ in range(after):
            yield 0

    def until(self, what, most=50):
        for _ in range(most):
            if what(self.k.s):
                return True
            yield 0
        return False

    def result(self, name, ok, **more):
        self.log("probe", name=name, ok=bool(ok), **more)

    def options(self, role):
        """Menu, options, moogle row, one to the right, and out again."""
        before = dict(self.k.s["rules"])
        yield from self.tap(Y, 10)
        yield from self.until(lambda s: s["me"] and s["me"][0]["menu"])
        yield from self.tap(Z, 10)
        opened = yield from self.until(lambda s: s["options"]["open"])
        self.result("options page opens", opened, role=role)
        if opened:
            for _ in range(8):
                if self.k.s["options"]["cursor"] == 4:
                    break
                yield from self.tap(DOWN)
            rows = list(self.k.s["options"]["rows"])
            yield from self.tap(RIGHT, 10)
            now = list(self.k.s["options"]["rows"])
            self.result("circle can be changed on the page" if role == "host" else "circle cannot be changed on the page", (now != rows) == (role == "host"), role=role, before=rows, after=now)
            if role == "host":                               # and back: the test goes on with what was asked for
                yield from self.tap(LEFT, 10)
            yield from self.tap(B, 20)
            yield from self.until(lambda s: not s["options"]["open"])
        for _ in range(4):
            if not self.k.s.get("me") or not self.k.s["me"][0]["menu"]:
                break
            yield from self.tap(B, 12)
        for _ in range(25):
            yield 0
        self.result("options are what they were", self.k.s.get("rules") == before, role=role, before=before, after=self.k.s.get("rules"))

    def map(self):
        """A guest's directions must not move the caravan: only the host's do."""
        before = self.k.s.get("journey")
        for b in (RIGHT, UP, LEFT, DOWN):
            yield from self.tap(b, 10)
        now = self.k.s.get("journey")
        host_moves = any(m["head"] and not m["online"] for m in self.k.s["caravan"]["members"])
        self.result("a guest does not drive the caravan", before == now or host_moves, before=before, after=now)


def friends_out(s):
    return sum(m["out"] and m["online"] for m in s["caravan"]["members"]) > 1
