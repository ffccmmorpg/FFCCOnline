"""Hands for a run whose bots are switched off: py drive.py <run> [--pc a] <step> <step> ...

  A  B  X  Y  Z  L  R  START  UP  DOWN  LEFT  RIGHT      pressed once; several at a time with +, e.g. L+R
  UP*50                     held for so many frames of the game (25 are a second)
  wait:30                   nothing, for so many frames
  until:window  until:free  until:map  until:weapon_0 (any scene)     waits for that, at most 40 seconds of the game
  walk:120,-40              goes straight there (x,z), as far as it gets
  shot:name                 a picture; its path is printed
  state                     what the game says right now, in full

Every call ends with one line about where things stand. Then the controller is free again: also for keyboard and controller."""
import argparse, json, math, pathlib, time

import games
import link
from link import *
from play import pid_alive

KEYS = {n.upper(): b for b, n in NAMES.items()}


def short(s):
    m = s["me"][0] if s.get("me") else {}
    return dict(scene=s.get("scene"), map=s.get("map"), frame=s.get("frame"), at=[round(v) for v in m.get("at", ())], hp=m.get("hp"), full=m.get("full"), gil=m.get("gil"), free=m.get("free"), menu=m.get("menu"),
                windows=[(w["waits"], w["choice"], w["choices"]) for w in s.get("windows", ())], page=s["page"][14] if s.get("page") and s.get("scene") == "world" else None, row=s["page"][19] if s.get("page") and s.get("scene") == "world" else None,
                near=sorted({t["is"] for t in s.get("things", ()) if m.get("at") and math.dist(t["at"], m["at"]) < 60}), host=s.get("caravan", {}).get("host"), paused=s.get("paused"), node=(s.get("journey") or {}).get("node"))


def held(text):
    out = 0
    for name in text.upper().split("+"):
        if name not in KEYS:
            raise SystemExit("no such button: %s. There are %s" % (name, " ".join(KEYS)))
        out |= KEYS[name]
    return out


def walk(k, x, z, frames=700):
    near, best, since = 6, 1e9, 0
    for _ in range(frames):
        s = k.frame()
        if not s.get("me") or s["windows"]:
            break
        at = s["me"][0]["at"]
        d = math.hypot(x - at[0], z - at[2])
        if d < near:
            break
        best, since = (d, 0) if d < best - 1 else (best, since + 1)
        if since > 60:
            print("cannot get closer than", round(best))
            break
        c, n = math.cos(s["yaw"]), math.sin(s["yaw"])
        a, b = ((x - at[0]) * c + (z - at[2]) * n) / d, (-(x - at[0]) * n + (z - at[2]) * c) / d
        k.hold((LEFT if a > .38 else RIGHT if a < -.38 else 0) | (UP if b > .38 else DOWN if b < -.38 else 0))
    k.hold(0)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("run")
    p.add_argument("steps", nargs="*")
    p.add_argument("--pc", default="a")
    o = p.parse_args()
    run = games.RUNS / o.run
    if not (run / "pid").exists() or not pid_alive(int((run / "pid").read_text())):
        raise SystemExit("this run is not going on")
    if o.pc not in json.loads((run / "switch.json").read_text())["off"] and any(x != "state" and not x.startswith("shot:") for x in o.steps):
        raise SystemExit("the bot has this controller: py play.py %s --off first" % o.run)
    k = Link("%s-%s-%s" % (o.run, o.pc, (run / "pid").read_text().strip()), lambda: pid_alive(int((run / "pid").read_text())), hands=False)
    if not k.read():
        raise SystemExit("this game says nothing (yet)")
    try:
        for x in o.steps:
            what, _, value = x.partition(":")
            if what == "state":
                print(json.dumps(k.read()))
            elif what == "wait":
                k.wait(int(value))
            elif what == "walk":
                walk(k, *map(float, value.split(",")))
            elif what == "shot":
                path = games.shot(run / o.pc, "hand-" + value)
                for _ in range(100):
                    if path and path.exists():
                        break
                    time.sleep(0.05)
                print(path)
            elif what == "until":
                name, _, of = value.partition("=")
                if name not in ("window", "map", "scene", "free"):       # just the name of a scene
                    name, of = "scene", name
                holds = dict(window=lambda s: any(w["waits"] for w in s["windows"]), map=lambda s: s["scene"] == "world" and s.get("page") and s["page"][14] == 4 and s["page"][8] == 2, scene=lambda s: s["scene"] == of,
                             free=lambda s: s.get("me") and s["shown"] & 1 and s["me"][0]["free"] and not s["windows"])[name]
                if not k.wait(1000, holds):
                    print("waited in vain for", value)
                    break
            else:
                keys, _, frames = x.partition("*")
                k.press(held(keys), int(frames or 2), 8)
    finally:
        k.let_go()
    print(json.dumps(short(k.read())))


if __name__ == "__main__":
    main()
