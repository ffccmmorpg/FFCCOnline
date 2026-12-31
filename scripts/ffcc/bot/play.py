"""Bots play the game: py play.py <run name> [options]. The skill "play-testing" tells how to read what comes out.

  --pcs 1..4          games on this PC, each with one player; the first one is the host
  --start river_0     where the journey begins ("camp": as in the story)
  --moogle fast|standard|carrier
"""
import argparse, ctypes, json, os, pathlib, shutil, subprocess, sys, time

import games, goals
from land import Land
from link import B, GameGone, Link
from watch import Watch

HERE = pathlib.Path(__file__).resolve()
MOOGLE = {"fast": (1, 200), "standard": (1, 100), "carrier": (0, 100)}


def free_memory():
    """In GB, what this PC has left."""
    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ("all", "free", "pages", "pages_free", "own", "own_free", "more")]
    m = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m.free / 2 ** 30


def wait_for_room(pcs, run, patience=1200):
    """Other games and programs run on this PC, too: a test must not take the last memory from them."""
    need, began = 1 + 2 * pcs, time.monotonic()
    while (left := free_memory()) < need:
        if time.monotonic() - began > patience:
            shutil.rmtree(run)
            raise SystemExit("only %.1f GB of memory are free; %d games need %d. End another run first." % (left, pcs, need))
        if time.monotonic() - began < 5:
            print("only %.1f GB of memory are free, %d are needed: waiting for up to %d minutes" % (left, need, patience // 60), flush=True)
        time.sleep(1)
        if (run / "stop").exists():
            shutil.rmtree(run)
            raise SystemExit("stopped while it waited")


def thinks(p, s, player, log):
    """One frame of thinking with the way it takes written down."""
    way = []

    def watch(frame, event, _):
        if not frame.f_code.co_filename.endswith(("player.py", "levels.py", "bosses.py", "gear.py", "kit.py")):
            return None
        if event == "return":
            way.append("%s:%d" % (frame.f_code.co_name, frame.f_lineno))
        return watch
    sys.settrace(watch)
    try:
        return p.frame(s)
    finally:
        sys.settrace(None)
        act = player.act
        player.land.doubt()
        log("idle", act=player.act_name, line=act.gi_frame.f_lineno if act is not None and getattr(act, "gi_frame", None) else None, goal=player.goal, whole=player.land.whole, thought=way[-14:])


def bot(args):
    """One player, in a process of its own."""
    from player import Player
    a = json.loads(args)
    out = pathlib.Path(a["out"])
    diary = open(out / "bot.jsonl", "a", buffering=1)
    track = open(out / "track.jsonl", "a", buffering=1 << 14)      # where it was, every five frames: see track.py
    trace = open(out / "trace.jsonl", "w") if a["trace"] else None
    began = a["began"]                                       # the same clock as the pictures and events
    k = Link(a["name"], lambda: pid_alive(a["pid"]))

    def log(what, **more):
        diary.write(json.dumps(dict(t=round(time.monotonic() - began, 2), frame=k.s.get("frame", 0), what=what, **more)) + "\n")
    k.read()
    ready = lambda: sum(m["online"] for m in k.s["caravan"]["members"]) >= a["pcs"]
    want = {int(r): v for r, v in a["want"].items()}
    invited = lambda: a["first"] or (out.parent / "invited").exists()
    switch = Switch(out.parent, out.name)
    p = Player(k, Land(k, a["ground"]), log, a["kind"], a["seed"], a["carry"], want, ready, a["joint"], invited)
    p.menus.may_join = lambda: a["early"] or (out.parent / "arrived").exists()
    p.wipe = (out.parent / "wipe").exists
    p.hurry = a["hurry"]
    p.patient = a["first"] and a["seed"] // 10 % 2 == 0
    p.menus.server = a["server"]
    if a["probe"]:
        from probe import Probe
        p = Probe(p)
    still = 0
    try:
        while not (k.book() and k.s):
            k.hold(p.frame(k.frame()))
        k.joint = k.book()["joint"]
        getattr(p, "p", p).lore.read(k.book())
        while True:
            s = k.frame()
            if not switch.on(s):
                if switch.changed:
                    leaving = s["frame"] + 100
                if (keeping := getattr(p, "p", p).world.keeping) and s["frame"] - keeping < 1500:
                    k.hold(p.frame(s))                       # in the middle of saving nobody lets go
                    continue
                if leaving and s["frame"] < leaving and any(m.get("menu") for m in s.get("me", ())):
                    k.hold(B if s["frame"] % 14 < 5 else 0)  # first its own menu is closed: who comes after it finds the player free
                    continue
                if leaving is not None:
                    leaving = None
                    log("bot off", scene=s.get("scene"))
                    k.let_go()                               # keyboard and controller, or drive.py, have the player now
                continue
            player = getattr(p, "p", p)
            player.world.aim = switch.aim
            if switch.changed:
                log("bot on", scene=s.get("scene"), aim=switch.aim)
                player.act = player.act_name = player.route = player.goal = None      # it looks around anew: anything may have happened
            still = 0 if k.held or not s.get("me") or s["me"][0]["hp"] <= 0 or s["scene"] == "world" else still + 1
            if still and still % 400 == 200:                 # hands in the lap for so long: which thought ends in doing nothing?
                k.hold(thinks(p, s, player, log))
            else:
                began_at, worked, asked = time.perf_counter(), time.process_time(), player.land.asked
                k.hold(p.frame(s))
                took = time.perf_counter() - began_at
                if took > 0.06 and s["scene"] != "world":    # the game does not wait: at 4x speed these are six frames
                    log("slow", ms=round(took * 1000), worked=round((time.process_time() - worked) * 1000), ways=player.land.asked - asked, goal=" ".join(map(str, player.told or ()))[:40], act=player.act_name)
            if s["frame"] % 5 == 0 and s.get("me") and s["scene"] != "world":
                m = s["me"][0]
                track.write(json.dumps((s["frame"], s["scene"], [round(v, 1) for v in m["at"]], k.held, player.act_name if player.act else None, player.why, " ".join(map(str, player.told or ()))[:40],
                                        m["state"], m["free"], m["hp"], int(s["shown"] & 1 and not s["windows"] and not m["menu"] and not s["prizes"]), player.host, round(time.time(), 3))) + "\n")
            if a["trace"] and k.s.get("me"):
                m = k.s["me"][0]
                foes = [(f["n"], f["kind"], f["state"], f["sub"], f["frame"], f["hp"], round(f["at"][0], 1), round(f["at"][2], 1), f["turn"], f["size"]) for f in k.s["monsters"] if f["hp"] > 0 and abs(f["at"][0] - m["at"][0]) + abs(f["at"][2] - m["at"][2]) < 70]
                if foes:
                    trace.write(json.dumps((k.s["frame"], k.held, m["state"], m["sub"], m["frame"], m["hp"], round(m["at"][0], 1), round(m["at"][2], 1), m["turn"], m["free"], m["command"], m["charged"], foes)) + "\n")
            if k.s["frame"] % 250 == 0:
                if trace:
                    trace.flush()
                (out / "bot.json").write_text(json.dumps(p.count))
    except GameGone:
        pass
    finally:
        k.let_go()
        (out / "bot.json").write_text(json.dumps(p.count))


class Switch:
    """Whether the bot has the controller of this PC: switch.json in the run's folder, written by the runner alone."""

    def __init__(self, run, pc):
        self.path, self.pc, self.was, self.stamp, self.what, self.changed = run / "switch.json", pc, True, 0, {}, False

    @property
    def aim(self):
        return self.what.get("aim")

    def on(self, s):
        if s["frame"] % 5 == 0:
            try:
                stamp = self.path.stat().st_mtime_ns
                if stamp != self.stamp:
                    self.what, self.stamp = json.loads(self.path.read_text()), stamp
            except (OSError, ValueError):
                pass                                         # just being written
        now = self.pc not in self.what.get("off", ())
        self.changed, self.was = now != self.was, now
        return now


def own_exe(built):
    """A copy of the newest build to play with: so the next build never has to wait for a run. Old copies go when nobody plays them."""
    copy = built.with_name("FFCCOnline-bot-%x.exe" % built.stat().st_mtime_ns)
    for old in built.parent.glob("FFCCOnline-bot-*.exe"):
        if old != copy:
            try:
                old.unlink()
            except OSError:
                pass
    if not copy.exists():
        part = copy.with_suffix(".%d.part" % os.getpid())
        shutil.copy2(built, part)
        try:
            os.replace(part, copy)
        except OSError:                                      # another run has just made the same one
            part.unlink(missing_ok=True)
    return copy


def write(path, what):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(what))
    for _ in range(50):
        try:
            return os.replace(tmp, path)
        except PermissionError:                              # somebody reads it at this moment
            time.sleep(0.01)


def order(run, o):
    """An order to a run that is going on: --off, --on, --until, --then, --speed-now."""
    if not (run / "pid").exists() or not pid_alive(int((run / "pid").read_text())):
        raise SystemExit("this run is not going on: %s" % run)
    goals.Goal(o.until)
    if (o.on or o.off) and json.loads((run / "run.json").read_text()).get("prepared"):
        raise SystemExit("this is boss practice with made-up characters: it ends with the fight")
    n = time.time_ns()
    write(run / "orders.json", dict(n=n, off=o.off, on=o.on, pc=o.pc, until=o.until, then=o.then, speed=o.speed_now))
    for _ in range(100):
        time.sleep(0.05)
        try:
            state = json.loads((run / "state.json").read_text())
        except (OSError, ValueError):
            continue
        if state.get("order") == n:
            return print(json.dumps(state))
    print("the run has not answered yet; see", run / "state.json")


BOSSES = "river_1 gob_2 mine_3 kinoko_1 ruin_2 gigas_8 lava_2 fort_1 cave_2 water_1 desert_2 swamp_3 city_2 meteo_2 last_3 last_4 meteo_3".split()


def pid_alive(pid):
    import ctypes
    h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)
    if not h:
        return False
    code = ctypes.c_ulong()
    ctypes.windll.kernel32.GetExitCodeProcess(h, ctypes.byref(code))
    ctypes.windll.kernel32.CloseHandle(h)
    return code.value == 259


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("run")
    p.add_argument("--pcs", type=int, default=1, choices=range(1, 5))
    p.add_argument("--port", type=int, default=0, help="of the run's own server; 0: any free one")
    p.add_argument("--seconds", type=float, default=120, help="of real time, from the moment somebody plays")
    p.add_argument("--speed", type=int, default=4, help="how much faster than real; on a server that is not on this PC always 1")
    p.add_argument("--start", default="river_0")
    p.add_argument("--prepared", type=int, default=0, help="PRACTICE ONLY: characters as after so many levels (0 to 14: artifacts, weapon, armour, stones), to see whether a boss's mechanics work. Taken only for a boss's own scene, and the run ends with the fight. Everywhere else characters have what they earned")
    p.add_argument("--from", dest="after", default="", metavar="RUN", help="go on where this earlier run stopped, with its caravan and characters as they were saved: a long journey in stages")
    p.add_argument("--hurry", action="store_true", help="straight on to the exit: only what stands in the way is fought (for a whole year or the whole game)")
    p.add_argument("--until", default="", help="a scene, 'done', 'place:weapon_0', 'won:mine_0', 'year:2', 'saved' and so on, joined with +: see goals.py")
    p.add_argument("--then", default="stop", choices=("stop", "off"), help="what comes at --until: the run ends, or the bots let go and the game stays open for you (or drive.py)")
    p.add_argument("--off", action="store_true", help="to a run that is going on: the bots let go of the controllers, the game runs on")
    p.add_argument("--on", action="store_true", help="to a run that is going on: the bots play again, with --until up to the next point")
    p.add_argument("--pc", default="", help="with --off and --on: only these, e.g. b")
    p.add_argument("--speed-now", type=int, default=0, help="to a run that is going on: this fast from now on")
    p.add_argument("--by-hand", type=float, default=3600, help="seconds that a run with its bots switched off waits before it ends by itself")
    p.add_argument("--moogle", default="fast", choices=MOOGLE)
    p.add_argument("--loot", default="shared", choices=("shared", "each"), help="each: every PC gets its own, so everybody has magic soon")
    p.add_argument("--circle", type=int, default=100, choices=(100, 125, 150, 200))
    p.add_argument("--kinds", default="fighter,healer,mage,fighter")
    p.add_argument("--no-joint", action="store_true")
    p.add_argument("--probe", action="store_true", help="also try what a guest must not be able to do")
    p.add_argument("--trace", action="store_true", help="every frame of every fight, to learn from (trace.jsonl)")
    p.add_argument("--join", default="level", choices=("level", "early"), help="guests set out once the host stands in the level, or at once (while it still watches the way there)")
    p.add_argument("--strangers", action="store_true", help="guests join through the list of open caravans")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--late", type=float, default=0, help="seconds of real time after which the guests start")
    p.add_argument("--quit", default="", help="<pc>:<seconds>: this game is ended then, as if the PC had crashed")
    p.add_argument("--wipe", type=float, default=0, help="after so many seconds of play everybody lets themselves be beaten, once: what happens after that? With an even seed a guest continues first, otherwise the host")
    p.add_argument("--server", default="", help="play on this server and not on one of our own; only when its owner agrees")
    p.add_argument("--width", type=int, default=640)
    p.add_argument("--resolution", type=int, default=1)
    p.add_argument("--smooth", action="store_true", help="High Framerates on")
    p.add_argument("--textures", action="store_true")
    p.add_argument("--fail-fast", action="store_true")
    p.add_argument("--exe", type=pathlib.Path, nargs="+", default=[games.REPO / "build-ffcc" / "FFCCOnline.exe"],
                   help="several: one for each PC, e.g. of another region; the last one is for all the rest")
    p.add_argument("--disc", nargs="+", help="the unpacked disc for every --exe, where it is not the one of the settings")
    p.add_argument("--replace", action="store_true", help="throw an older run of this name away")
    p.add_argument("--own-ground", action="store_true", help="know nothing of what other runs have seen of the ground and its walls: to repeat a finding exactly")
    p.add_argument("--stop", action="store_true", help="end this run, which was started elsewhere")
    p.add_argument("--config", type=pathlib.Path, default=None)
    o = p.parse_args()
    o.speed = max(1, min(8, o.speed))
    if o.server and o.server.split(":")[0] not in ("127.0.0.1", "localhost"):
        if o.speed != 1:
            print("another server than this PC's: normal speed")
        o.speed = 1                                          # others play there, and the line's delay would count more
        if o.prepared:
            raise SystemExit("--prepared changes the characters: only on a server of our own")
        if bad := [n for n in ("probe", "strangers", "wipe", "quit", "late") if getattr(o, n)]:
            raise SystemExit("other people play there, nothing is tried out on them: not with --" + " --".join(bad))
        if o.pcs > 2 or o.seconds > 900:
            raise SystemExit("on somebody else's server at most 2 PCs and 900 seconds")
        o.start = "camp"                                     # and no jumps: from the camp, as everybody
    if o.prepared:
        if o.start not in BOSSES or o.after:
            raise SystemExit("--prepared is for practice against a boss: --start one of " + " ".join(BOSSES))
        if o.then != "stop":
            raise SystemExit("--prepared ends with the fight: made-up characters go nowhere else")
        o.until = "done"                                     # nothing that was given is taken along
    if not o.after and o.start != "camp" and not goals.known(o.start):
        raise SystemExit("--start: a scene such as river_0, or camp; not " + o.start)
    if o.smooth and o.speed != 1:
        print("--smooth draws between the frames by the real clock: normal speed")
        o.speed = 1
    if o.after:
        old = json.loads((games.RUNS / o.after / "run.json").read_text())
        if old.get("prepared"):
            raise SystemExit("the characters of %s were made up for practice: no journey starts from them" % o.after)
        if not any(a == "--start" or a.startswith("--start=") for a in sys.argv):
            o.start = "camp"
    o.moogle, o.pace = MOOGLE[o.moogle] if (way := o.moogle) else (1, 100)
    if o.start == "camp":
        o.start = ""
    run = games.RUNS / o.run
    if o.stop:
        return games.end(run)
    if o.off or o.on or o.speed_now:
        return order(run, o)
    goal = goals.Goal(o.until)
    if (run / "pid").exists() and pid_alive(int((run / "pid").read_text())):
        raise SystemExit("this run is still going on: py play.py %s --stop ends it; --until is an order only together with --on, --off or --speed-now; a new run needs another name" % o.run)
    if o.replace and (run / "run.json").exists():
        shutil.rmtree(run)
    if run.exists():
        raise SystemExit("there is a run of this name already: %s" % run)
    run.mkdir(parents=True)
    (run / "pid").write_text(str(os.getpid()))
    wait_for_room(o.pcs, run)
    o.port = o.port or games.free_port()
    if o.exe == p.get_default("exe"):
        o.exe = [own_exe(o.exe[0])]
    kinds = (o.kinds.split(",") * 4)[:4]
    if way == "carrier" and o.pcs == 1:
        raise SystemExit("somebody else has to fight and fetch the keys: --moogle carrier needs --pcs 2 or more")
    if way == "carrier":
        kinds[o.pcs - 1] = "carrier"
    (run / "run.json").write_text(json.dumps(dict(vars(o), way=way, kinds=kinds[:o.pcs]), default=str, indent=1))
    want = {2: "One each" if o.loot == "each" else "Shared", 3: {"fast": "Fast", "standard": "Standard", "carrier": "Off"}[way], 4: "Original" if o.circle == 100 else "%d%%" % o.circle}
    server, all_games, bots, watch = None, {}, [], None
    ended, ended_at, links = "time is up", 0, {}
    try:
        if not o.server:
            server = games.Server(run, o.port)
        t0 = time.monotonic()

        def begin(letter, n):
            g = all_games[letter] = games.Game(run, letter, o.port, o)
            links[letter] = Link(g.name, g.alive, hands=False)
            bots.append(subprocess.Popen([sys.executable, str(HERE), "--bot", json.dumps(dict(
                name=g.name, pid=g.process.pid, out=str(g.out), ground=str(run / "ground" if o.own_ground else games.RUNS / "ground"), kind=kinds[n], seed=o.seed * 10 + n, first=n == 0, carry=kinds[n] == "carrier",
                want=want, pcs=1 if o.late else o.pcs, joint=not o.no_joint, began=t0, early=o.join == 'early', hurry=o.hurry, probe=o.probe, trace=o.trace, server=o.server or '127.0.0.1'))], stdout=open(g.out / "bot.txt", "wb"), stderr=subprocess.STDOUT, creationflags=games.LOW))
        begin("a", 0)
        watch = Watch(run, links, {l: (lambda l=l: all_games[l].alive()) for l in "abcd"}, o.speed)
        watch.began = t0
        waiting = [(l, n) for n, l in enumerate("abcd"[:o.pcs]) if n]
        leaves = o.quit.split(":") if o.quit else None
        state = dict(off="", aim=goal.place, speed=o.speed, reached="", order=0)
        write(run / "switch.json", dict(off="", aim=goal.place))
        write(run / "state.json", state)
        then, hand, last = o.then, 0.0, time.monotonic()     # hand: seconds without bots, which do not count
        orders = run / "orders.json"

        def switch(off, why):
            state.update(off=off, aim=goal.place)
            write(run / "switch.json", dict(off=off, aim=goal.place))
            watch.off = set(off)
            for pc in links:
                watch.event(pc, "bots", off=off, why=why)
        began = None                                         # --seconds is time in the game: a busy PC takes long to start
        while time.monotonic() - (began or t0) - hand < (o.seconds if began else 150):
            now = time.monotonic()
            if began and set(state["off"]) >= set(links):
                hand += now - last
                if hand > o.by_hand:
                    ended = "nobody has gone on by hand"
                    break
            last = now
            if orders.exists():
                try:
                    said = json.loads(orders.read_text())
                    orders.unlink()
                except (OSError, ValueError):
                    said = None
                if said:
                    who = said["pc"] or "".join(links)
                    if said["until"]:
                        goal, then = goals.Goal(said["until"]), said["then"]
                    elif said["on"]:
                        goal = goals.Goal("")
                    if said["off"] or said["on"]:
                        switch("".join(sorted(set(state["off"]) | set(who) if said["off"] else set(state["off"]) - set(who))), "ordered")
                    if said["speed"]:
                        state["speed"] = max(1, min(8, said["speed"])) if o.speed > 1 else 1
                        watch.speed = state["speed"]
                        for k in links.values():
                            k.pace(state["speed"])
                    state.update(order=said["n"], reached="")
                    write(run / "state.json", state)
            if not began and any(k.s and k.s.get("online") for k in links.values()):
                began = time.monotonic()
            if (run / "stop").exists():
                ended = "stopped"
                break
            if waiting and time.monotonic() - t0 >= (o.late or 0.5):
                begin(*waiting.pop(0))
            watch.look()
            if o.wipe and began and time.monotonic() - began > o.wipe:
                (run / "wipe").touch()
            if leaves and began and time.monotonic() - began > float(leaves[1]):
                watch.event(leaves[0], "left", why="its game was ended by the test")
                watch.since.pop(("runs", leaves[0]), None)
                all_games[leaves[0]].stop()
                leaves = None
            s = links["a"].s
            if s and (s["menu"]["page"] == 8 or s["online"]):
                (run / "invited").touch()                    # "come, I am there"
            if s.get("me") and s["shown"] & 1:
                (run / "arrived").touch()
            if o.prepared and s and s.get("scene") == "ffcc_2":
                ended = "everybody fell"
                break
            first = next((l for l in links if all_games[l].alive()), "a")        # with --quit a the others go on
            if goal.look(links[first].s or {}):
                watch.event("a", "reached", goal=goal.text)
                if then == "stop":
                    ended = "reached " + goal.text
                    break
                print("reached %s: the bots have let go. py play.py %s --on goes on" % (goal.text, o.run), flush=True)
                state["reached"] = goal.text
                goal = goals.Goal("")
                switch("".join(links), "reached")
                write(run / "state.json", state)
            if not any(g.alive() for g in all_games.values()):
                ended = "no game is left"
                break
            if any(b.poll() not in (None, 0) for b, l in zip(bots, links) if all_games[l].alive()):
                ended = "a bot has failed"
                break
            time.sleep(0.004)
        if not began:
            ended = "nobody got past the menus"
            watch.alarm("a", ended)
        dead = [n for n, b in enumerate(bots) if b.poll() not in (None, 0)]
        for n in dead:
            watch.alarm("abcd"[n], "the bot itself has failed", see="bot.txt")
        watch.wanted.append("the end")
        watch.any_shot = 0
        watch.pictures({pc: links[pc].s for pc in links if all_games[pc].alive()})
        for _ in range(40):                                  # until the last pictures are written
            time.sleep(0.1)
            if all((run / pc / ("%04d-%s.png" % (watch.n, pc))).exists() for pc in links if all_games[pc].alive()):
                break
        time.sleep(0.3)
        ended_at = watch.now()
    except KeyboardInterrupt:
        ended, ended_at = "stopped", watch.now() if watch else 0
    except BaseException as e:
        ended, ended_at = "the runner has failed: %s: %s" % (type(e).__name__, e), watch.now() if watch else 0
        raise
    finally:
        for b in bots:
            b.terminate()
        for g in all_games.values():
            g.stop()
        if server:
            server.stop()
        bosses = {n: dict(health=m, lowest=l, beaten=l <= 0) for n, (m, l) in (watch.chiefs if watch else {}).items()}
        summary = dict(ended=ended, bosses=bosses, kind="boss practice with made-up characters" if o.prepared else "natural" + (", set down in " + o.start if o.start else "") + (", after " + o.after if o.after else ""), seconds=ended_at, frames={pc: k.s.get("frame") for pc, k in links.items()}, scene={pc: k.s.get("scene") for pc, k in links.items()}, events=watch.totals if watch else {},
                       bots={l: json.loads((run / l / "bot.json").read_text()) for l in links if (run / l / "bot.json").exists()},
                       alarms=[json.loads(x) for x in (open(run / "alarms.jsonl") if (run / "alarms.jsonl").exists() else ())])
        (run / "summary.json").write_text(json.dumps(summary, indent=1))
    print(json.dumps({k: v for k, v in summary.items() if k != "alarms"}))
    print(len(summary["alarms"]), "alarms;", run)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--bot"]:
        bot(sys.argv[2])
    else:
        main()
