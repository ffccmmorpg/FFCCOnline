"""Starts what a run needs, all of it on this PC and in a folder of its own: a server and one game per player.
Nothing of the user's is read or written: every game has its own UserData in the run's folder."""
import hashlib, json, os, pathlib, re, shutil, socket, subprocess, sys, time

HERE = pathlib.Path(__file__).resolve()
REPO = HERE.parents[3]
RUNS = pathlib.Path(os.environ.get("FFCC_BOT_RUNS", REPO.parent / "test-runs" / "bot"))
PEOPLE = [("Mira", 3, 1), ("Tom", 0, 0), ("Rolf", 1, 0), ("Elda", 2, 1)]      # name, tribe (0 Clavat, 1 Lilty, 2 Yuke, 3 Selkie), gender
LOW = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)


def number(*of):
    """A caravan's or character's number: another one for every run, so that no two tests ever meet. The same for the same run."""
    return hashlib.sha256(" ".join(map(str, of)).encode()).hexdigest()[:32]


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def door(cid):
    return hashlib.sha256(("door" + cid).encode()).hexdigest()[:16]


class Game:
    def __init__(self, run, letter, port, opts):
        self.letter, self.out, self.home = letter, run / letter, run / letter / "home"
        self.name = "%s-%s-%d" % (run.name, letter, os.getpid())
        n = "abcd".index(letter)
        self.who, tribe, gender = PEOPLE[n]
        online = self.home / "UserData" / "online"
        for d in ("characters", "caravans"):
            (online / d).mkdir(parents=True)
        exe = opts.exe[min(n, len(opts.exe) - 1)]
        shared = exe.parent / "UserData"
        config = (opts.config or next(f for f in (shared / "Config.toml", REPO.parent / "wiicompiled" / "build-ffcc" / "UserData" / "Config.toml") if f.exists())).read_text()      # where the game's disc is
        disc = dict(dvd_root=json.dumps(opts.disc[min(n, len(opts.disc) - 1)])) if opts.disc else {}
        for key, value in dict(disc, window_width=opts.width, window_height=opts.width * 3 // 4, window_x=20 + n * (opts.width + 10), window_y=40, resolution_multiplier=opts.resolution,
                               dynamic_framerate="true" if opts.smooth else "false", texture_replacements="true" if opts.textures else "false").items():
            config, found = re.subn(r"(?m)^%s\s*=.*$" % key, "%s = %s" % (key, value), config)
            if not found:
                config = config.replace("[video]\n", "[video]\n%s = %s\n" % (key, value), 1)
        (self.home / "UserData" / "Config.toml").write_text(config)
        if (shared / "Cache").is_dir():
            shutil.copytree(shared / "Cache", self.home / "UserData" / "Cache")
        uid, caravan = number(run.name, os.getpid(), n), number(run.name, os.getpid(), "caravan")
        (online / "servers.json").write_text(json.dumps(dict(servers=[dict(address=opts.server or "127.0.0.1:%d" % port, name="Test")])))
        (online / "characters" / (uid + ".json")).write_text(json.dumps(dict(uid=uid, name=self.who, tribe=tribe, gender=gender, look=1, trade=2, data="")))
        if letter == "a" or not opts.strangers:            # strangers join through the list of open caravans
            (online / "caravans" / (caravan + ".json")).write_text(json.dumps(dict(id=caravan, name="Tipa", crest=1, salt="", key="", members=[], stamp="", history=[], data="", year=1, played=5,
                                                                                   prizes=0)))
        if opts.after and (old := RUNS / opts.after / letter / "home" / "UserData" / "online").is_dir():
            for d in ("characters", "caravans"):
                shutil.rmtree(online / d)
                shutil.copytree(old / d, online / d)
        env = {k: v for k, v in os.environ.items() if not k.startswith("WIICOMPILED_")}
        env.update(WIICOMPILED_BOT=self.name, WIICOMPILED_HOME=str(self.home), WIICOMPILED_SHOT_DIR=str(self.out), WIICOMPILED_NO_POPUP="1", WIICOMPILED_ONLINE_LOG="1",
                   WIICOMPILED_STALL_SECONDS="30", WIICOMPILED_SPEED=str(opts.speed))
        if opts.prepared:
            env["WIICOMPILED_BOT_PREPARED"] = str(opts.prepared)
        if opts.fail_fast:
            env["WIICOMPILED_FAIL_FAST"] = "1"
        if opts.start and letter == "a":                    # where the journey begins; everybody else has to find their way there
            env.update(WIICOMPILED_ONLINE_GOTO=opts.start, WIICOMPILED_ONLINE_GOTO_FRONT="1")
        tools = REPO.parent / "tools" / "llvm-mingw" / "bin"
        env["PATH"] = str(tools) + os.pathsep + env["PATH"]
        self.log = open(self.out / "game.log", "wb")
        self.process = subprocess.Popen([str(exe)], cwd=self.home, env=env, stdout=self.log, stderr=self.log, creationflags=LOW)
        note(run, self.process)

    def alive(self):
        return self.process.poll() is None

    def stop(self):
        if self.alive():
            self.process.terminate()
            self.process.wait(15)
        self.log.close()


def image(pid):
    """The program behind a process number, or nothing."""
    import ctypes
    h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)
    if not h:
        return ""
    name, size = ctypes.create_unicode_buffer(1024), ctypes.c_ulong(1024)
    ctypes.windll.kernel32.QueryFullProcessImageNameW(h, 0, name, ctypes.byref(size))
    ctypes.windll.kernel32.CloseHandle(h)
    return name.value


def born(pid):
    """When this process began: the same number can be given to another one later."""
    import ctypes
    h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)
    if not h:
        return 0
    t = [ctypes.c_ulonglong() for _ in range(4)]
    ctypes.windll.kernel32.GetProcessTimes(h, *(ctypes.byref(x) for x in t))
    ctypes.windll.kernel32.CloseHandle(h)
    return t[0].value


def end(run):
    """Ends a run from outside: asks its runner first, and clears away what a runner that is gone has left. Nothing else is touched."""
    if not run.is_dir():
        raise SystemExit("there is no such run: %s" % run)
    (run / "stop").touch()
    for _ in range(80):
        if (run / "summary.json").exists():
            return print("ended:", run)
        time.sleep(0.25)
    for line in (run / "pids.txt").read_text().splitlines() if (run / "pids.txt").exists() else ():
        pid, when, program = line.split(" ", 2)
        if born(int(pid)) == int(when) and os.path.normcase(image(int(pid))) == os.path.normcase(program):
            subprocess.run(["taskkill", "/F", "/PID", pid], capture_output=True)
            print("stopped", pid, program)


def note(run, process):
    with open(run / "pids.txt", "a") as f:
        f.write("%d %d %s\n" % (process.pid, born(process.pid), image(process.pid)))


def shot(out, name):
    """The game takes the picture itself, so it shows exactly what a player saw."""
    path = pathlib.Path(out) / (name + ".png")
    tmp = pathlib.Path(out) / ("request-%d.tmp" % os.getpid())
    for _ in range(20):
        try:
            tmp.write_text(str(path))
            os.replace(tmp, pathlib.Path(out) / "shot_request.txt")
            return path
        except PermissionError:
            time.sleep(0.01)
    return None


class Server:
    def __init__(self, run, port):
        self.log = open(run / "server.log", "wb")
        self.process = subprocess.Popen([sys.executable, str(REPO / "server" / "caravan_server.py"), "--host", "127.0.0.1", "--port", str(port), "--name", "Test"], stdout=self.log, stderr=self.log)
        note(run, self.process)
        for _ in range(100):                                 # until it answers; and it must be ours, not somebody else's on that port
            time.sleep(0.2)
            if self.process.poll() is not None:
                raise SystemExit("the server did not start: see " + str(run / "server.log"))
            with socket.socket() as s:
                if not s.connect_ex(("127.0.0.1", port)):
                    break
        time.sleep(0.3)
        if self.process.poll() is not None:
            raise SystemExit("the server did not start: see " + str(run / "server.log"))

    def stop(self):
        self.process.terminate()
        self.process.wait(10)
        self.log.close()
