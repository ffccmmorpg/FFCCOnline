"""The admin's web page of the caravan server: who is online, the caravans, the log, and bans by address.

caravan_server.py starts it when --admin-port is given; admin.html beside this file is the page. In the data folder it keeps
    events-<day>.jsonl   the log, one JSON object per line; days older than --keep-days are deleted
    stats.txt            every login since the statistics were last cleared, with hashes in place of characters and addresses
    bans.json            banned addresses
    admin.json           the login (a PBKDF2 hash) and the browsers that stay logged in (hashes of their cookies)
    servers.json         only if you put it there: {"key": "...", "others": ["https://b.example.org/admin"]}. This page then shows those
                         servers too. They let it in by the same key, which is in a file like this one beside them
The first start makes up a password and prints it. Whoever forgets it deletes admin.json and restarts the server.

It speaks plain HTTP and listens on this machine only, unless told otherwise: put a web server with HTTPS in front.
"""
import asyncio, collections, datetime, hashlib, hmac, http.client, ipaddress, json, os, re, secrets, ssl, threading, time, urllib.parse

ROUNDS = 200000
YEAR, DAY = 365 * 86400, 86400
KEEP = 5000               # lines of the log in memory
MOST = 500                # lines in one answer
MAX_BODY = 8 * 1024
CONNECTIONS = 64
TRIES, LOCKED = 8, 900    # wrong passwords from one address, and the seconds it then has to wait
SAME_VISIT = 120          # seconds: a character who is back within this time has not logged in again
MOST_LOGINS = 300         # logins that count from one address in a day
COOKIE = "caravans_admin"
LOCAL = ("127.0.0.1", "::1")


class Wrong(Exception):
    """A request that cannot be carried out; the text is shown on the page."""


def write(path, value):
    """Never leaves half a file behind."""
    with open(os.open(path + ".new", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w", encoding="utf-8") as f:
        json.dump(value, f)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + ".new", path)


def load(path, default):
    if not os.path.exists(path):
        return default
    with open(path, encoding="utf-8") as f:
        return json.load(f)


# ---------------------------------------------------------------- the log
class Journal:
    """Lines are {id, k: kind, w: what, c: caravan, cn: its name, who, ip}; the id is the time in microseconds."""

    def __init__(self, folder, days, log):
        self.folder, self.days, self.log = folder, days, log
        self.recent = collections.deque(maxlen=KEEP)
        self.last = 0
        self.caravans = {}               # door -> {name, last, who: [names]}, also of those that are not here any more
        self.file, self.day = None, ""
        for name in self.files():
            for line in self.lines(name):
                self.remember(line)

    def files(self):
        return sorted(n for n in os.listdir(self.folder) if re.fullmatch(r"events-\d{4}-\d\d-\d\d\.jsonl", n))

    def lines(self, name):
        try:
            with open(os.path.join(self.folder, name), encoding="utf-8", errors="replace") as f:
                for text in f:
                    try:
                        line = json.loads(text)
                        if type(line["id"]) is int and all(isinstance(line[k], str) for k in ("k", "w", "c", "cn", "who", "ip")):
                            yield line
                    except (ValueError, KeyError, TypeError):
                        pass                     # cut off in the middle of writing
        except FileNotFoundError:
            pass

    def remember(self, line):
        self.recent.append(line)
        self.last = max(self.last, line["id"])
        if line["c"]:
            about = self.caravans.pop(line["c"], None) or {"name": "", "who": []}
            about.update(name=line["cn"] or about["name"], last=line["id"])
            if line["k"] == "join" and line["who"] not in about["who"]:
                about["who"] = (about["who"] + [line["who"]])[-64:]
            self.caravans[line["c"]] = about     # the latest at the end
            if len(self.caravans) > 1000:
                del self.caravans[next(iter(self.caravans))]

    def add(self, kind, what, caravan="", name="", who="", ip=""):
        line = {"id": max(self.last + 1, time.time_ns() // 1000), "k": kind, "w": what, "c": caravan, "cn": name, "who": who, "ip": ip}
        self.remember(line)
        try:
            day = datetime.date.today().isoformat()
            if day != self.day:
                if self.file:
                    self.file.close()
                self.file = open(os.path.join(self.folder, f"events-{day}.jsonl"), "a", encoding="utf-8")
                self.day = day
                oldest = (datetime.date.today() - datetime.timedelta(days=self.days)).isoformat()
                for old in self.files():
                    if old[7:17] < oldest:
                        os.remove(os.path.join(self.folder, old))
            self.file.write(json.dumps(line, separators=(",", ":")) + "\n")
            self.file.flush()
        except OSError as e:                     # a full disk must not stop the games
            self.log(f"the log cannot be written: {e}")

    def find(self, recent, before, count, fits):
        """The newest lines before that one, the oldest of them first, and whether there are more. Runs beside the server."""
        out = []
        for line in reversed(recent):
            if line["id"] < before and fits(line):
                out.append(line)
                if len(out) > count:
                    return out[count - 1::-1], True
        if len(recent) == KEEP:
            before = min(before, recent[0]["id"])
            day = datetime.date.fromtimestamp(before / 1e6).isoformat()
            for name in reversed(self.files()):
                if name[7:17] > day:
                    continue
                out += [l for l in reversed(list(self.lines(name))) if l["id"] < before and fits(l)][:count + 1 - len(out)]
                if len(out) > count:
                    return out[count - 1::-1], True
        return out[::-1], False


# ---------------------------------------------------------------- the statistics
class Stats:
    """Kept apart from the log, which forgets. A line is "start <time> <salt>", "login <time> <character> <address> <caravan>"
    or "peak <time> <players>"."""

    def __init__(self, path, log):
        self.path, self.log = path, log
        self.left = {}                           # character -> when it was last here
        self.forget()
        if os.path.exists(path):
            with open(path, encoding="ascii", errors="replace") as f:
                for line in f:
                    try:
                        self.take(*line.split())
                    except (ValueError, TypeError, OverflowError, OSError):
                        pass                     # cut off in the middle of writing
        if not self.salt:
            self.clear(0)

    def forget(self):
        self.salt, self.since, self.peak = "", 0, (0, 0)
        self.days = {}                           # day -> [logins, characters, {address: logins}, most players at once, caravans]
        self.caravans = {}                       # door -> [logins, characters]
        self.logins, self.who, self.addresses = 0, set(), set()

    def day(self, when):
        return self.days.setdefault(datetime.date.fromtimestamp(when), [0, set(), {}, 0, set()])

    def take(self, kind, when, *rest):
        when = int(when)
        if kind == "start":
            self.salt, = rest
            self.since = when
        elif kind == "peak":
            day, n = self.day(when), int(rest[0])
            day[3] = max(day[3], n)
            if n > self.peak[0]:
                self.peak = (n, when)
        elif kind == "login":
            who, address, door = rest
            day, caravan = self.day(when), self.caravans.setdefault(door, [0, set()])
            self.logins += 1; day[0] += 1; caravan[0] += 1
            for group in (self.who, day[1], caravan[1]):
                group.add(who)
            self.addresses.add(address)
            day[4].add(door)
            day[2][address] = day[2].get(address, 0) + 1

    def note(self, *words):
        self.take(*words)
        try:
            with open(self.path, "a", encoding="ascii") as f:
                f.write("\n" + " ".join(map(str, words)))
        except OSError as e:
            self.log(f"the statistics cannot be written: {e}")

    def clear(self, players):
        self.forget()
        if os.path.exists(self.path):
            os.remove(self.path)
        self.note("start", int(time.time()), secrets.token_hex(16))
        if players:
            self.players(players)

    def hashed(self, value):
        return hmac.new(self.salt.encode(), value.encode(), hashlib.sha256).hexdigest()[:16]

    def joined(self, uid, host, door):
        now = time.time()
        who, address = self.hashed(uid), self.hashed(host)
        self.left = {w: t for w, t in self.left.items() if now - t < SAME_VISIT}
        if who not in self.left and self.day(now)[2].get(address, 0) < MOST_LOGINS:
            self.note("login", int(now), who, address, door)

    def gone(self, uid):
        self.left[self.hashed(uid)] = time.time()

    def players(self, n):
        now = time.time()
        if n > self.day(now)[3]:
            self.note("peak", int(now), n)

    def show(self):
        today = datetime.date.today()

        def period(name, days):
            chosen = [d for day, d in self.days.items() if 0 <= (today - day).days < days]
            return {"name": name, "logins": sum(d[0] for d in chosen), "players": len(set().union(*(d[1] for d in chosen))),
                    "addresses": len(set().union(*(d[2] for d in chosen))), "peak": max((d[3] for d in chosen), default=0),
                    "caravans": len(set().union(*(d[4] for d in chosen)))}
        return {"since": self.since, "peakAt": self.peak[1],
                "periods": [period("Today", 1), period("Last 7 days", 7), period("Last 30 days", 30),
                            {"name": "In all", "logins": self.logins, "players": len(self.who), "addresses": len(self.addresses), "peak": self.peak[0],
                             "caravans": len(self.caravans)}],
                "days": [{"day": day.isoformat(), "logins": d[0], "players": len(d[1]), "addresses": len(d[2]), "peak": d[3], "caravans": len(d[4])}
                         for day, d in sorted(self.days.items(), reverse=True) if d[0] or d[3]][:90]}


# ---------------------------------------------------------------- bans
def addresses(text):
    """What a ban covers: an address, a range (203.0.113.0/24) or the beginning of one (203.0.113.*)."""
    text = text.strip()
    start = re.fullmatch(r"((?:\d{1,3}\.){1,3})\*", text)
    if start:
        parts = start[1].count(".")
        text = start[1] + ".".join("0" * (4 - parts)) + f"/{parts * 8}"
    try:
        net = ipaddress.ip_network(text, strict=False)
    except ValueError:
        raise Wrong("That is not an address. Examples: 203.0.113.7, 203.0.113.*, 203.0.113.0/24, 2001:db8::/64")
    if net.version == 6 and net.network_address.ipv4_mapped and net.prefixlen >= 96:
        net = ipaddress.ip_network((net.network_address.ipv4_mapped, net.prefixlen - 96), strict=False)
    if net.version == 6 and net.prefixlen > 64 and not net.is_loopback:
        net = net.supernet(new_prefix=64)        # one person has all of it
    if net.prefixlen < (8 if net.version == 4 else 32):
        raise Wrong("That would ban too many people.")
    return net


def shown(net):
    return str(net.network_address) if net.prefixlen == net.max_prefixlen else str(net)


class Bans:
    def __init__(self, path):
        self.path = path
        self.list = [dict(b, net=addresses(b["address"])) for b in load(path, [])]

    def save(self):
        write(self.path, [{k: v for k, v in b.items() if k not in ("net", "said")} for b in self.list])

    def current(self):
        now = time.time()
        if any(b["until"] and b["until"] <= now for b in self.list):
            self.list = [b for b in self.list if not b["until"] or b["until"] > now]
            self.save()
        return self.list

    def hit(self, host):
        try:
            net = ipaddress.ip_network(host, strict=False)
        except ValueError:
            return None
        return next((b for b in self.current() if b["net"].version == net.version and net.subnet_of(b["net"])), None)

    def add(self, address, minutes, reason):
        net = addresses(address)
        self.list = [b for b in self.list if b["net"] != net]
        now = int(time.time())
        self.list.append({"address": shown(net), "since": now, "until": now + minutes * 60 if minutes else 0, "reason": reason, "net": net})
        self.save()
        return self.list[-1]

    def lift(self, address):
        before = len(self.list)
        self.list = [b for b in self.list if b["address"] != address]
        self.save()
        return len(self.list) < before


# ---------------------------------------------------------------- the login
class Login:
    def __init__(self, path, log):
        self.path = path
        self.data = load(path, None)
        self.brief = {}                          # logins that do not outlive the server
        self.failures = {}                       # address -> [wrong passwords, when the last one was]
        self.working = asyncio.Lock()            # hashing takes a while: one at a time
        if self.data is None:
            password = secrets.token_urlsafe(12)
            self.put(password)
            log(f"admin page: log in with the password {password} (you can change it on the page)")

    @staticmethod
    def hashed(password, salt):
        return hashlib.pbkdf2_hmac("sha256", password.encode(), bytes.fromhex(salt), ROUNDS).hex()

    def put(self, password):
        salt = secrets.token_hex(16)
        self.data = {"salt": salt, "hash": self.hashed(password, salt), "sessions": {}}
        self.brief = {}
        write(self.path, self.data)

    async def right(self, password, host):
        """Counts wrong ones, also those that arrive at the same time."""
        async with self.working:
            now = time.time()
            self.failures = {h: f for h, f in self.failures.items() if now - f[1] < LOCKED}
            count = self.failures.get(host, [0])[0]
            if count >= TRIES:
                raise Wrong("Too many wrong passwords. Wait a quarter of an hour.")
            good = await asyncio.to_thread(self.hashed, password, self.data["salt"])
            if hmac.compare_digest(good, self.data["hash"]):
                self.failures.pop(host, None)
                return True
            self.failures[host] = [count + 1, now]
            return False

    def open(self, stay):
        token = secrets.token_hex(32)
        now = time.time()
        for held in (self.data["sessions"], self.brief):
            for key in [k for k, until in held.items() if until <= now]:
                del held[key]
        (self.data["sessions"] if stay else self.brief)[self.key(token)] = int(now) + (YEAR if stay else DAY)
        if stay:
            write(self.path, self.data)
        return token

    @staticmethod
    def key(token):
        return hashlib.sha256(token.encode()).hexdigest()

    def knows(self, token):
        key = self.key(token)
        return max(self.data["sessions"].get(key, 0), self.brief.get(key, 0)) > time.time()

    def close(self, token):
        self.brief.pop(self.key(token), None)
        if self.data["sessions"].pop(self.key(token), None):
            write(self.path, self.data)


# ---------------------------------------------------------------- other servers on this page
class Other:
    """The admin's page of another server, asked by this one. One request at a time, over a connection that stays open."""
    PATIENCE = 6
    PAUSE = 5                 # seconds without trying again, after it did not answer
    LOOK = ("state", "stats", "logs")
    DO = ("ban", "unban", "kick", "clearstats")

    def __init__(self, url, key):
        self.url, self.key = urllib.parse.urlsplit(url.rstrip("/")), key
        if self.url.scheme not in ("http", "https") or not self.url.hostname:
            raise SystemExit(f"servers.json: {url} is not like https://b.example.org/admin")
        self.name = self.url.hostname
        self.line, self.lock, self.silent = None, threading.Lock(), 0

    def connect(self):
        if self.url.scheme == "https":
            return http.client.HTTPSConnection(self.url.hostname, self.url.port, timeout=self.PATIENCE, context=ssl.create_default_context())
        return http.client.HTTPConnection(self.url.hostname, self.url.port, timeout=self.PATIENCE)

    def hang_up(self):
        if self.line:
            self.line.close()
        self.line = None

    def talk(self, what, body):
        """Runs beside the server."""
        headers = {"X-Servers-Key": self.key, "X-Admin": "1", "Content-Type": "application/json"}
        with self.lock:
            if time.monotonic() < self.silent:
                raise Wrong(f"{self.name} does not answer.")
            while True:
                used = self.line is not None
                try:
                    self.line = self.line or self.connect()
                    self.line.request("POST" if body is not None else "GET", f"{self.url.path}/api/{what}", body, headers)
                    r = self.line.getresponse()
                    status, value = r.status, json.loads(r.read())
                    break
                except (OSError, http.client.HTTPException, ValueError) as e:
                    self.hang_up()
                    if used and isinstance(e, ConnectionError):      # it had been closed in the meantime (RemoteDisconnected is one of these)
                        continue
                    self.silent = time.monotonic() + self.PAUSE
                    raise Wrong(f"{self.name} does not answer.")
        if status in (401, 403):
            raise Wrong(f"{self.name} does not accept the key of this server.")
        if status != 200 or not isinstance(value, dict):
            raise Wrong(str(value.get("error")) if isinstance(value, dict) else f"{self.name} gave a strange answer.")
        return value

    async def ask(self, what, body=None):
        return await asyncio.to_thread(self.talk, what, body)

    async def brief(self):
        try:
            about = await self.ask("brief")
            self.name = str(about["name"])
            return {"name": self.name, "players": int(about["players"]), "there": True}
        except (Wrong, KeyError, TypeError, ValueError):
            return {"name": self.name, "players": 0, "there": False}


# ---------------------------------------------------------------- the page
class Admin:
    def __init__(self, server, cs, folder, days):
        os.makedirs(folder, mode=0o700, exist_ok=True)
        self.server, self.cs = server, cs
        self.started = time.time()
        self.journal = Journal(folder, days, cs.log)
        self.bans = Bans(os.path.join(folder, "bans.json"))
        self.login = Login(os.path.join(folder, "admin.json"), cs.log)
        shared = load(os.path.join(folder, "servers.json"), {})
        self.key = shared.get("key", "")
        if shared and len(self.key) < 32:
            raise SystemExit("servers.json: the key needs 32 characters or more")
        self.others = [Other(url, self.key) for url in shared.get("others", [])]
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "admin.html"), "rb") as f:
            self.page = f.read()
        self.open = 0
        self.stats = Stats(os.path.join(folder, "stats.txt"), cs.log)
        server.journal, server.banned = self.journal, self.banned
        server.on_change = lambda: self.stats.players(self.players())
        server.on_join = self.joined
        server.on_leave = lambda c: self.stats.gone(c.uid)

    def players(self):
        return sum(c.players for c in self.server.clients if c.caravan)

    def joined(self, c):
        self.stats.joined(c.uid, c.host, c.caravan)
        self.stats.players(self.players())

    def banned(self, host):
        ban = self.bans.hit(host)
        if ban and time.time() - ban.get("said", 0) > 3600:      # a game that keeps trying is noted once an hour
            ban["said"] = time.time()
            self.note("ban", "is banned and was turned away", ip=host)
        return bool(ban)

    def note(self, kind, what, **about):
        self.cs.log(" ".join(x for x in (about.get("ip"), about.get("who"), what) if x))
        self.journal.add(kind, what, **about)

    # ---- what there is to see
    def where(self, c):
        if c.caravan is None:
            return "choosing a caravan"
        if c not in self.server.travelling.get(c.caravan, []):
            return "in camp"
        name = self.cs.place_name(c.place) if c.place else ""
        return name[:1].upper() + name[1:] if name else "on the way"

    def person(self, c):
        s = self.server
        return {"id": c.id, "name": c.names() if c.name else "", "ip": c.host, "caravan": c.caravan or "",
                "in": s.caravans[c.caravan]["name"] if c.caravan else "", "where": self.where(c), "since": int(c.joined if c.caravan else c.came),
                "n": c.players if c.caravan else 0, "out": c in s.travelling.get(c.caravan, []),
                "host": bool(c.area) and s.hosts.get((c.caravan, c.area)) is c}

    def visits(self, door):
        logins, who = self.stats.caravans.get(door, (0, ()))
        return {"logins": logins, "unique": len(who)}

    def caravan(self, door):
        s = self.server
        row = s.summary(door)
        here = s.online(door)
        out = s.travelling.get(door, [])
        about = {c.uid: self.person(c) for c in here}
        members = [dict({k: m[k] for k in ("name", "tribe", "gender", "trade", "seen")}, now=about.get(m["uid"])) for m in s.caravans[door]["members"]]
        members.sort(key=lambda m: (m["now"] is None, -m["seen"]))
        return {"id": door, "name": row["name"], "crest": row["crest"], "prizes": row["prizes"], "locked": row["locked"], "year": row["year"],
                "played": row["played"], "saves": len(s.caravans[door]["history"]) if row["played"] else 0, "leader": row["head"],
                "players": sum(c.players for c in here), "pcs": len(here), "where": self.where(out[0]) if out else "In camp" if here else "",
                "saved": bool(s.caravans[door]["stamp"]), "members": members, **self.visits(door)}

    def state(self):
        s = self.server
        people = [self.person(c) for c in s.clients if c.caravan or (time.time() - c.came > 5 and not c.writer.is_closing())]       # games that only look whether the server is there
        joined = [c for c in s.clients if c.caravan]
        return {"name": s.name, "up": int(time.time() - self.started), "now": int(time.time()), "max": s.max_players,
                "players": self.players(), "pcs": len(joined),
                "caravans": sorted((self.caravan(d) for d in s.caravans), key=lambda c: (-c["players"], c["name"].lower())),
                "past": [{"id": d, "name": c["name"], "last": c["last"] // 1000000, "who": c["who"], **self.visits(d)}
                         for d, c in reversed(self.journal.caravans.items()) if d not in s.caravans][:300],
                "people": sorted(people, key=lambda p: (not p["caravan"], p["name"].lower())),
                "bans": [{k: b[k] for k in ("address", "since", "until", "reason")} for b in reversed(self.bans.current())]}

    def brief(self):
        return {"name": self.server.name, "players": self.players(), "there": True}

    async def logs(self, ask):
        def number(key, usual):
            text = ask.get(key, "")
            return int(text) if re.fullmatch(r"\d{1,18}", text) else usual
        caravan, words, kinds = ask.get("c", ""), ask.get("q", "").lower()[:100], set(filter(None, ask.get("k", "").split(",")))
        after = number("after", 0)
        fits = lambda l: (l["id"] > after and (not caravan or l["c"] == caravan) and (not kinds or l["k"] in kinds)
                          and (not words or words in f"{l['who']} {l['ip']} {l['cn']} {l['w']}".lower()))
        recent = list(self.journal.recent)
        if after and (len(recent) < KEEP or after >= recent[0]["id"]):
            found, more = [l for l in recent if fits(l)], False
            found, more = found[-MOST:], len(found) > MOST
        else:
            found, more = await asyncio.to_thread(self.journal.find, recent, number("before", 1 << 60), max(1, min(number("n", 200), MOST)), fits)
        return {"lines": found, "more": more, "last": recent[-1]["id"] if recent else 0}

    # ---- what there is to do
    def turn_out(self, host_fits, why, gone):
        out = [c for c in self.server.clients if host_fits(c)]
        for c in out:
            self.server.turn_out(c, why, gone)
        return len(out)

    def do_ban(self, m):
        minutes = m.get("minutes") or 0
        if type(minutes) is not int or not 0 <= minutes <= 10 * 365 * 1440:
            raise Wrong("The minutes are not valid.")
        reason = self.cs.plain(m.get("reason"), 200)
        ban = self.bans.add(self.asked(m, "address"), minutes, reason)
        self.note("ban", f"was banned {'for ' + self.cs.span(minutes * 60) if minutes else 'for good'}" + (f": {reason}" if reason else ""), ip=ban["address"])
        n = self.turn_out(lambda c: self.bans.hit(c.host) is ban, self.cs.BANNED, "was banned")
        return f"{ban['address']} is banned. " + (f"{n} {'game was' if n == 1 else 'games were'} disconnected." if n else "Nobody was connected from there.")

    def do_unban(self, m):
        address = self.asked(m, "address")
        if not self.bans.lift(address):
            raise Wrong("That ban is gone already.")
        self.note("ban", "is no longer banned", ip=address)
        return f"{address} may play again."

    def do_kick(self, m):
        who = self.asked(m, "id")
        if not self.turn_out(lambda c: c.id == who, "The server's admin has disconnected you.", "was disconnected by the admin"):
            raise Wrong("That player has left already.")
        return "The player was disconnected and may come back."

    def do_clearstats(self, m):
        self.stats.clear(self.players())
        self.note("admin", "cleared the statistics", who="Admin")
        return "The statistics start again from now."

    @staticmethod
    def asked(m, key):
        value = m.get(key)
        if not isinstance(value, str) or not 0 < len(value) <= 100:
            raise Wrong("Something is missing.")
        return value

    # ---- HTTP: one request per connection
    async def serve(self, reader, writer):
        self.open += 1
        try:
            if self.open <= CONNECTIONS:
                status, headers, body = await asyncio.wait_for(self.answer(reader, writer), 30)
                head = [f"HTTP/1.1 {status}", f"Content-Length: {len(body)}", "Connection: close", "Cache-Control: no-store", "X-Frame-Options: DENY",
                        "X-Content-Type-Options: nosniff", "Referrer-Policy: no-referrer", *headers]
                writer.write("\r\n".join(head).encode("latin-1") + b"\r\n\r\n" + body)
                await asyncio.wait_for(writer.drain(), 30)
        except (asyncio.TimeoutError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
            pass
        except Exception as e:
            self.cs.log(f"admin page: internal error {type(e).__name__}: {e}")
        finally:
            self.open -= 1
            writer.close()

    async def answer(self, reader, writer):
        def reply(status, value, *headers):
            return status, ["Content-Type: application/json", *headers], json.dumps(value).encode()

        lines = (await reader.readuntil(b"\r\n\r\n")).decode("latin-1").split("\r\n")
        first = lines[0].split(" ")
        if len(first) != 3 or first[0] not in ("GET", "POST"):
            return reply("400 Bad Request", {"error": "Not a request."})
        headers = {}
        for line in lines[1:]:
            name, _, value = line.partition(":")
            headers[name.strip().lower()] = value.strip()
        path, _, query = first[1].partition("?")
        host = (writer.get_extra_info("peername") or ("?",))[0]
        secure = False
        if host in LOCAL:                        # a web server in front of us says who is asking
            host = headers.get("x-forwarded-for", host).split(",")[-1].strip()
            secure = headers.get("x-forwarded-proto") == "https"
        host = self.cs.network(host)
        if first[0] == "GET" and path == "/":
            return "200 OK", ["Content-Type: text/html; charset=utf-8", "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
                              "script-src 'unsafe-inline'; connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"], self.page
        if not path.startswith("/api/"):
            return reply("404 Not Found", {"error": "There is nothing here."})
        what = path[5:]
        token = next((v for k, _, v in (c.strip().partition("=") for c in headers.get("cookie", "").split(";")) if k == COOKIE), "")
        known = bool(token) and self.login.knows(token)
        friend = bool(self.key) and hmac.compare_digest(headers.get("x-servers-key", "").encode(), self.key.encode())      # the page of another server
        if friend and what not in ("brief", *Other.LOOK, *Other.DO):
            return reply("403 Forbidden", {"error": "Not allowed."})
        known = known or friend
        there = re.fullmatch(r"at/(\d{1,2})/([a-z]+)", what)
        if there:
            if not known:
                return reply("401 Unauthorized", {"error": "login"})
            n, what = int(there[1]), there[2]
            if not 0 < n <= len(self.others) or what not in (Other.LOOK if first[0] == "GET" else Other.DO):
                return reply("404 Not Found", {"error": "There is nothing here."})
        # The cookie goes to the folder it came from (api/), whatever address the page has.
        def cookie(value, age):
            return f"Set-Cookie: {COOKIE}={value}; HttpOnly; SameSite=Strict" + ("; Secure" if secure else "") + (f"; Max-Age={age}" if age is not None else "")

        if first[0] == "GET":
            if not known:
                return reply("401 Unauthorized", {"error": "login"})
            if there:
                try:
                    return reply("200 OK", await self.others[n - 1].ask(what + ("?" + query if query else "")))
                except Wrong as e:
                    return reply("502 Bad Gateway", {"error": str(e)})
            if what == "servers":
                return reply("200 OK", {"servers": [self.brief(), *await asyncio.gather(*(o.brief() for o in self.others))]})
            if what == "brief":
                return reply("200 OK", self.brief())
            if what == "state":
                return reply("200 OK", self.state())
            if what == "stats":
                return reply("200 OK", self.stats.show())
            if what == "logs":
                return reply("200 OK", await self.logs(dict(urllib.parse.parse_qsl(query))))
            return reply("404 Not Found", {"error": "There is nothing here."})
        if headers.get("x-admin") != "1":      # other sites cannot make a browser send this
            return reply("403 Forbidden", {"error": "Not allowed."})
        size = headers.get("content-length", "")
        if not re.fullmatch(r"\d{1,6}", size) or int(size) > MAX_BODY:
            return reply("413 Content Too Large", {"error": "Too much."})
        try:
            m = json.loads(await reader.readexactly(int(size)))
        except (ValueError, RecursionError):
            m = None
        if not isinstance(m, dict):
            return reply("400 Bad Request", {"error": "Not a request."})
        try:
            if there:
                return reply("200 OK", await self.others[n - 1].ask(what, json.dumps(m).encode()))
            if what == "login":
                if not await self.login.right(self.asked(m, "password"), host):
                    self.note("admin", "gave a wrong password for this page", ip=host)
                    raise Wrong("That password is not right.")
                stay = m.get("stay") is True
                self.note("admin", "logged in to this page", who="Admin", ip=host)
                return reply("200 OK", {}, cookie(self.login.open(stay), YEAR if stay else None))
            if not known:
                return reply("401 Unauthorized", {"error": "login"})
            if what == "logout":
                self.login.close(token)
                return reply("200 OK", {}, cookie("", 0))
            if what == "password":
                new = self.asked(m, "new")
                if len(new) < 8:
                    raise Wrong("The new password needs at least 8 characters.")
                if not await self.login.right(self.asked(m, "old"), host):
                    raise Wrong("The current password is not right.")
                self.login.put(new)
                self.note("admin", "changed the password of this page", who="Admin", ip=host)
                return reply("200 OK", {"done": "The password is changed. Other browsers have to log in again."}, cookie(self.login.open(True), YEAR))
            act = {"ban": self.do_ban, "unban": self.do_unban, "kick": self.do_kick, "clearstats": self.do_clearstats}.get(what)
            if act:
                return reply("200 OK", {"done": act(m)})
            return reply("404 Not Found", {"error": "There is nothing here."})
        except Wrong as e:
            return reply("400 Bad Request", {"error": str(e)})


async def start(server, cs, args):
    admin = Admin(server, cs, args.data, args.keep_days)
    listener = await asyncio.start_server(admin.serve, args.admin_host or None, args.admin_port, limit=16 * 1024)
    cs.log(f"admin page: http://{args.admin_host or '<this machine>'}:{args.admin_port}/")
    admin.listener = listener
    return admin
