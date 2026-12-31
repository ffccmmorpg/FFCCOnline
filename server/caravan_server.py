#!/usr/bin/env python3
"""Caravan server for the FFCC PC port: a meeting place for caravans, and who is around in each scene.

    python caravan_server.py                         listen on every address, port 27440
    python caravan_server.py --name "Moonbase" --port 27440

    python caravan_server.py --admin-port 8092       with a web page for whoever runs it (admin_web.py, beside this file)

Needs Python 3.8 or newer and nothing else. It never needs or sees game files, and it stores no caravans: every member's
PC keeps a copy of the caravan (its "copy": name, crest, password key, members, progress). Whoever wants to play opens
the caravan here with theirs; the list shows the caravans that somebody is with right now.

Protocol 2: one JSON object per line over TCP. Requests carry "op" and are answered in order with "ok";
pushed notices carry "ev" instead. Passwords never travel: the client derives a key with PBKDF2 and proves
that it has it by answering a one-time challenge (join); members have the key in their copy.

A caravan's real id is a secret of its members. Others know it by its "door", a hash of the id, so that nobody can
open somebody else's caravan with a made-up copy.

Whoever comes to a caravan first is its host: the caravan goes on with the progress in their copy, they set out first, and
only their saves count. When the host leaves, the next one takes over with the progress as it is.

Every save has a random "stamp", and a copy lists the stamps of the saves before it. A save is taken in when it
continues the one the caravan is at; everybody in the caravan then gets the new copy.

Travellers send "at" (their scene and what their characters look like right now) and "tell" (something that just
happened) without waiting for an answer. Everyone in the same scene gets a "seen" notice about twelve times a second.
"""
import argparse, asyncio, base64, binascii, hashlib, hmac, ipaddress, json, math, os, re, secrets, sys, time

PROTO = 3                 # games up to 0.2.2 only look at this, and call a server with another number "Other version"
VERSION = "0.4.0"         # of the server, not of the game; only games made for it may join (kServerVersion in online_client.h)
MAX_LINE = 256 * 1024
MAX_SAVE = 64 * 1024
MAX_MEMBERS = 64
PROGRESS = ("stamp", "history", "data", "year", "played")
RULES = ("prizes", "loot", "limit", "moogle", "circle", "pace")
MAX_HISTORY = 1000       # stamps of earlier saves in a copy
HOLD = 600               # seconds a caravan stays here after its last member has gone
IDLE_SECONDS = 25          # clients ping every 8 s; a silent one must not keep the monsters frozen for its friends
BUILD = "12"
TICK = 0.08
MAX_AT = 2048             # bytes of one "at"
HOST_GRACE = 15           # seconds: a leader who comes later than this does not take over an area
MAX_TELL = 16 * 1024
MAX_DEPTH = 8             # lists within lists that are passed on; the clients read 16 deep
GOODBYE = 5               # seconds a closing connection has to take in what is waiting for it
PARTY = 4                 # players in one caravan at a time, as in the original; whoever creates it may choose fewer
CHOOSING = 600            # seconds a place is kept for somebody who is choosing a character before joining
GRANT = 15                # the same for one more player on a PC, until that PC says that they are there
LOST = ("lost the connection", "stopped answering and was taken out", "was replaced by a newer connection",
        "quit the game")      # a broken line often looks like the last
RETURN = 45               # and for a traveller whose connection was lost
MAP_TICKS = 2             # the world map's news go out every so many ticks
MAP_MOST = 24             # caravans that one player sees there, the nearest first
CROWD = 16                # characters who see each other in one place; more are split into groups
PER_HOST = 16             # connections from one address, so that nobody can take every place
NEW_PER_HOST = 60         # caravans one address may open in an hour
HERE = ("127.0.0.1", "::1")
NEWS_BURST, NEWS_PACE = 60, 2    # one address can cause so many lines in the log at once, and then one every so many seconds
AGAIN = 600              # seconds: a level that is reported as completed again within this time is the same one
BANNED = "You are banned from this server."
LEVELS = {"river": "River Belle Path", "gob": "Goblin Wall", "mine": "the Mine of Cathuriges", "kinoko": "the Mushroom Forest", "ruin": "Tida",
          "gigas": "Moschet Manor", "lava": "Mount Kilanda", "fort": "Daemon's Court", "cave": "Selepation Cave", "water": "Veo Lu Sluice",
          "desert": "the Lynari Desert", "swamp": "Conall Curach", "city": "Rebena Te Ra", "meteo": "Mount Vellenge", "last": "the Unknown Lands"}
PLACES = {"world": "the world map", "village": "Tipa", "castle": "Alfitaria", "weapon": "Marr's Pass", "magic": "Shella", "thief": "Leuda",
          "farm": "the Fields of Fum", "port": "a port", "magmell": "Mag Mell", "festa": "the Crystal Festival", "mog": "a moogle nest",
          "stream": "a miasma stream", "kai": "a meeting on the road", "tutorial": "the tutorial"}

class Refused(Exception):
    """A request the player can do something about; the text is shown in the game."""


def text(value, low, high, what):
    if not isinstance(value, str):
        raise Refused(f"{what} is missing.")
    value = value.strip()
    if not low <= len(value) <= high or not all(32 <= ord(c) < 127 for c in value):
        raise Refused(f"{what} must be {low} to {high} plain characters.")
    return value


def number(value, high, what):
    if type(value) is not int or not 0 <= value <= high:
        raise Refused(f"{what} is not valid.")
    return value


def hexed(value, size, what):
    if not isinstance(value, str) or not re.fullmatch("[0-9a-f]{%d}" % (size * 2), value):
        raise Refused(f"{what} is not valid.")
    return value


def finite(digits):
    value = float(digits)
    if not math.isfinite(value):
        raise ValueError("not a number")
    return value


def newer(a, b):
    """Whether version a is newer than b."""
    return [int(n) for n in a.split(".")] > [int(n) for n in b.split(".")]


def refuse(word):
    raise ValueError(word)


def read(line):
    """One message. NaN, Infinity and 1e999 are not JSON to anybody but Python, so they must not be passed on."""
    return json.loads(line, parse_float=finite, parse_constant=refuse)


def passable(value, depth=MAX_DEPTH):
    """Whether everybody's client can read this; what players tell each other is passed on as it is."""
    if isinstance(value, (list, dict)):
        if depth == 0:
            return False
        if isinstance(value, dict):
            return all(passable(v, depth - 1) for v in value.values())
        return all(passable(v, depth - 1) for v in value)
    return not isinstance(value, int) or abs(value) < 1 << 53


def network(host):
    """The address that limits count: a whole /64 for IPv6, which one person has to themselves."""
    try:
        ip = ipaddress.ip_address(host.split("%")[0])
    except ValueError:
        return host
    if ip.version == 6 and ip.ipv4_mapped:
        return str(ip.ipv4_mapped)
    return host if ip.version == 4 or ip.is_loopback else str(ipaddress.ip_network((ip, 64), strict=False))


def plain(value, limit):
    """Text from a client for the log."""
    return "".join(c for c in value if 32 <= ord(c) < 127)[:limit] if isinstance(value, str) else ""


def kind_of(scene):
    """river_0 and river_1 are parts of one level."""
    return scene.split("_")[0]


def place_name(scene):
    kind = kind_of(scene)
    return LEVELS.get(kind) or PLACES.get(kind) or plain(scene, 32) or "an unknown place"


def span(seconds):
    minutes = int(seconds) // 60
    return f"{minutes // 60} h {minutes % 60} min" if minutes >= 60 else f"{minutes} min" if minutes else f"{int(seconds)} s"


def on_map(area):
    return area.split("/")[0] == "world"


def cart(value):
    """Where a caravan stands on the world map: x, y, z in tenths, its turn in hundredths, on the ship, the stop it stands at (-1: on its way)."""
    if not isinstance(value, list) or len(value) != 6 or not all(type(v) is int and abs(v) <= 20000 for v in value):
        return None
    return value


def door_of(cid):
    return hashlib.sha256(("door" + cid).encode()).hexdigest()[:16]


def member(m):
    m = m if isinstance(m, dict) else {}
    out = {"uid": hexed(m.get("uid"), 16, "The character"), "name": text(m.get("name"), 1, 7, "The character's name")}
    for k, high in (("tribe", 3), ("gender", 1), ("look", 3), ("trade", 7)):
        out[k] = number(m.get(k), high, "The character")
    return out


def companions(listed):
    """The other players on somebody's PC: what the camp shows of them."""
    if not isinstance(listed, list) or len(listed) > 3:
        raise Refused("The players are damaged.")
    out = []
    for m in listed:
        m = m if isinstance(m, dict) else {}
        out.append({"name": text(m.get("name"), 1, 7, "The character's name")})
        for k, high in (("tribe", 3), ("gender", 1), ("look", 3)):
            out[-1][k] = number(m.get(k), high, "The character")
    return out


def progress(m):
    """The part of a copy that a save replaces."""
    stamp, history, data = m.get("stamp"), m.get("history"), m.get("data")
    if stamp == "":                                    # has not been saved yet
        return {"stamp": "", "history": [], "data": "", "year": 1, "played": number(m.get("played"), 1 << 40, "The date")}
    hexed(stamp, 8, "The save")
    if not isinstance(history, list) or len(history) > MAX_HISTORY or not isinstance(data, str):
        raise Refused("The save data is damaged.")
    for h in history:
        if h != "":
            hexed(h, 8, "The save")
    try:
        size = len(base64.b64decode(data, validate=True))
    except (binascii.Error, ValueError):
        raise Refused("The save data is damaged.")
    if not 1 <= size <= MAX_SAVE:
        raise Refused("The save data has the wrong size.")
    return {"stamp": stamp, "history": history, "data": data, "year": max(1, number(m.get("year"), 9999, "The year")),
            "played": number(m.get("played"), 1 << 40, "The date")}


def rules(m):
    """What the host may change at any time. A copy from before a rule existed has what was so then."""
    out = {"prizes": number(m.get("prizes", 0), 1, "The rule for prizes"),      # 0: one ring for everybody, 1: shared
           "loot": number(m.get("loot", 0), 1, "The rule for loot"),            # 0: whoever is first, 1: everybody gets their own
           "limit": number(m.get("limit", PARTY), PARTY, "The number of players"),
           "moogle": number(m.get("moogle", 1), 1, "The rule for the moogle"),  # 0: he stays away
           "circle": number(m.get("circle", 100), 200, "The size of the chalice's circle"),       # both in percent of the original
           "pace": number(m.get("pace", 100), 200, "The moogle's speed")}
    if out["limit"] < 2:
        raise Refused("The number of players is not valid.")
    if min(out["circle"], out["pace"]) < 100:
        raise Refused("The caravan's options are not valid.")
    return out


def clean(m):
    """A caravan's copy as a client sent it, with nothing in it that does not belong there."""
    if not isinstance(m, dict) or not isinstance(m.get("members"), list) or len(m["members"]) > MAX_MEMBERS:
        raise Refused("The caravan is damaged.")
    locked = bool(m.get("key"))
    out = {"id": hexed(m.get("id"), 16, "The caravan"), "name": text(m.get("name"), 1, 14, "The caravan's name"),
           "crest": number(m.get("crest"), 3, "The crest"),
           "salt": hexed(m.get("salt"), 16, "The password") if locked else "",
           "key": hexed(m.get("key"), 32, "The password") if locked else "",
           "members": [dict(member(o), seen=number(o.get("seen"), 1 << 40, "The date")) for o in m["members"]]}
    out.update(rules(m))
    out.update(progress(m))
    return out


class Client:
    def __init__(self, writer):
        self.writer = writer
        self.host = network((writer.get_extra_info("peername") or ("?",))[0])
        self.caravan = None      # its door, once joined
        self.uid = None
        self.name = None
        self.nonces = {}
        self.id = secrets.token_hex(4)   # what other players know this connection by; uid stays private
        self.area = ""                   # the scene this player is in, once out
        self.since = 0.0
        self.at = ""                     # this player's entry in "seen", ready to send
        self.saw = ""
        self.cart = None                 # where its caravan was last seen on the world map
        self.mapped = ""                 # the last news of the map it got
        self.size = 1                    # characters on this PC
        self.players = 1                 # the same, on the map too
        self.mates = []                  # who the others are, from the camp
        self.ready = 0                   # 1 to 3: that player is still choosing a character
        self.over = False                # more play there than the caravan has room for (games before build 9 do not ask)
        self.grant = (0, 0.0)            # places asked for, until when
        self.wants = None                # (door, since when): chooses a character for that caravan
        self.brought = (None, {})        # door, progress and options of the copy that this player opened a caravan with
        self.level = 0                   # for how many the level was filled with monsters
        self.welcome = False             # has said the right version
        self.came = self.joined = time.time()
        self.place = ""                  # the last scene; kept while the next one loads
        self.parts = set()               # the parts of this level that the player has seen
        self.hp = {}                     # player on this PC -> health
        self.gone = "lost the connection"        # what the log says when this connection ends

    def places(self):
        """Players here, whoever is still choosing a character included."""
        return max(self.players + (self.ready > 0), self.size, self.grant[0] if time.monotonic() < self.grant[1] else 0)

    def names(self):
        return " + ".join([self.name or "?"] + [m["name"] for m in self.mates])

    def send_text(self, line):
        # Positions are worthless once late: skip them for a client that cannot keep up.
        if self.writer.is_closing() or self.writer.transport.get_write_buffer_size() >= 64 * 1024:
            return False
        self.writer.write(line.encode())
        return True

    def close(self):
        """Say goodbye; whoever does not listen any more is cut off, with all that was waiting for them."""
        self.writer.close()
        asyncio.get_running_loop().call_later(GOODBYE, self.writer.transport.abort)

    def send(self, message):
        if not self.writer.is_closing():
            # A client that stops reading must not make the server hoard memory.
            if self.writer.transport.get_write_buffer_size() > 4 * MAX_LINE:
                self.writer.transport.abort()
                return
            self.writer.write(json.dumps(message, separators=(",", ":")).encode() + b"\n")


class Server:
    def __init__(self, name, max_players=128, max_caravans=200):
        self.groups = {}                 # area -> which caravans see each other there
        self.name, self.max_players, self.max_caravans = name, max_players, max_caravans
        self.caravans = {}       # door -> its copy
        self.empty = {}          # door -> since when nobody is with it
        self.clients = set()
        self.travelling = {}     # door -> [Client]; the host first
        self.heads = {}          # door -> uid of its host
        self.dropped = {}        # door -> uid of a host who lost the connection, and is it again if nobody has set out since
        self.kept = {}           # door -> {uid: (places, until when, host)}: travellers who lost their connection
        self.failures = {}       # host -> [times of wrong passwords]
        self.created = {}        # host -> [times of opened caravans]
        self.hosts = {}          # (door, area) -> the Client whose PC decides there
        self.completed = {}      # door -> (level, when)
        self.news = {}           # host -> [lines it may still cause, since when, whether that was noted]
        self.journal = None      # keeps what happens, for the web page
        self.banned = lambda host: False
        self.on_join = self.on_leave = lambda client: None       # for the statistics
        self.on_change = lambda: None
        self.checking, self.one_check = 0, asyncio.Lock()        # passwords typed on the web page

    # ---- the log
    def record(self, kind, what, client=None, cid=None, who=None):
        """One line of the log. Players cannot fill it: each address has an allowance."""
        host = client.host if client else ""
        if client:
            left, since, noted = self.news.get(host, (NEWS_BURST, time.monotonic(), False))
            now = time.monotonic()
            left = min(NEWS_BURST, left + (now - since) / NEWS_PACE)
            if left < 1:
                self.news[host] = (left, now, True)
                if noted:
                    return
                kind, what = "server", "causes too many log lines; some are left out"
            else:
                self.news[host] = (left - 1, now, noted and left < NEWS_BURST / 2)
            cid = cid or client.caravan
            who = who or (client.names() if client.name else "")
        caravan = self.caravans[cid]["name"] if cid in self.caravans else ""
        log(" ".join(x for x in (host, who, what, f"['{caravan}' {cid}]" if cid else "") if x))
        if self.journal:
            self.journal.add(kind, what, cid or "", caravan, who or "", host)

    def arrive(self, client, area):
        scene = area.split("/")[0]
        if not scene or scene == client.place:
            return
        same = kind_of(scene) == kind_of(client.place) and kind_of(scene) in LEVELS
        client.place, client.hp = scene, {}
        if not same:
            client.parts = set()
            self.record("area", f"entered {place_name(scene)}" if scene != "world" else "is on the world map", client)
        elif scene not in client.parts:
            part = scene.rpartition("_")[2]
            self.record("area", f"reached part {int(part) + 1 if part.isdigit() and len(part) < 3 else '?'} of {place_name(scene)}", client)
        client.parts.add(scene)

    def complete(self, client):
        """The prizes after a level are being chosen. Every PC of the caravan says so, some of them more than once."""
        cid, level, now = client.caravan, kind_of(client.place), time.monotonic()
        if level not in LEVELS:
            return
        before = self.completed.get(cid, ("", 0))
        self.completed[cid] = (level, now)
        if before[0] == level and now - before[1] < AGAIN:
            return
        there = [c for c in self.travelling.get(cid, []) if kind_of(c.place) == level]
        self.record("clear", f"completed {place_name(client.place)} (year {self.caravans[cid]['year']})", client,
                    who=", ".join(c.names() for c in there) or None)

    def falls(self, client, people):
        for a in people:                               # see WriteActor in online_client.cpp
            if not isinstance(a, list) or len(a) < 19 or not all(type(a[i]) is int for i in (0, 16, 17)) or not 0 <= a[0] <= 3 or a[17] <= 0:
                continue
            before, client.hp[a[0]] = client.hp.get(a[0]), a[16]
            if before is not None and (before > 0) != (a[16] > 0):
                self.record("fall", ("got up again in " if a[16] > 0 else "fell in ") + place_name(client.place), client, who=plain(a[18], 16))

    def turn_out(self, client, why, gone):
        """Disconnects a player, who is told why; the game does not come back by itself."""
        client.gone = gone
        client.send({"ev": "bye", "why": why})
        self.leave(client, gone)
        client.close()

    # ---- helpers
    def caravan(self, cid):
        copy = self.caravans.get(cid) if isinstance(cid, str) else None
        if copy is None:
            raise Refused("Nobody is with that caravan any more.")
        return copy

    def online(self, cid):
        return [c for c in self.clients if c.caravan == cid]

    def head(self, cid):
        """The caravan's host; None: nobody is with it."""
        return next((c for c in self.online(cid) if c.uid == self.heads.get(cid)), None)

    def choosing(self, cid, but=None):
        return sum(1 for c in self.clients if c is not but and c.wants and c.wants[0] == cid)

    def taken(self, cid, but=None, uid=None):
        """How many of the caravan's places are taken, without those of one client or character."""
        now = time.monotonic()
        n = sum(c.places() for c in self.online(cid) if c is not but and (uid is None or c.uid != uid)) + self.choosing(cid, but)
        return n + sum(places for who, (places, until, host) in self.kept.get(cid, {}).items()
                       if now < until and who != uid and (but is None or host != but.host))

    def need_room(self, cid, places, client, uid=None):
        limit = self.caravans[cid]["limit"]
        left = limit - self.taken(cid, client, uid)
        if places > left:
            raise Refused(f"This caravan is full: it is for {limit} players." if left < 1 or places == 1 or client.caravan == cid else
                          f"This caravan is for {limit} players and has room for {left} more.")

    def stop_choosing(self, client):
        wants, client.wants = client.wants, None
        if wants and wants[0] in self.caravans:
            self.announce(wants[0])

    def expire(self):
        """Places that were kept for somebody who did not come."""
        now, changed = time.monotonic(), set()
        for c in self.clients:
            if c.wants and now - c.wants[1] > CHOOSING:
                changed.add(c.wants[0])
                c.wants = None
            if c.grant[0] and now >= c.grant[1]:
                c.grant = (0, 0.0)
                changed.add(c.caravan)
        for cid, places in list(self.kept.items()):
            for uid in [uid for uid, k in places.items() if now >= k[1]]:
                del places[uid]
                changed.add(cid)
            if not places:
                del self.kept[cid]
        for cid in changed:
            if cid in self.caravans:
                self.announce(cid)

    def summary(self, cid):
        copy, out, head = self.caravan(cid), self.travelling.get(cid, []), self.head(cid)
        return {"id": cid, "name": copy["name"], "crest": copy["crest"], **{k: copy[k] for k in RULES}, "locked": bool(copy["key"]),
                "players": self.taken(cid), "choosing": self.choosing(cid),
                "online": len(self.online(cid)), "members": len(copy["members"]), "year": copy["year"],
                "played": copy["played"], "head": head.name if head else "", "out": out[0].name if out else "", "party": len(out),
                "where": next((c.area.split("/")[0] for c in out if c.area and not on_map(c.area)), ""),
                "map": any(c.area and on_map(c.area) for c in out)}

    def members(self, cid):
        here = {c.uid for c in self.online(cid)}
        out = {c.uid for c in self.travelling.get(cid, [])}
        players = {c.uid: (c.players, c.mates, c.ready, c.id) for c in self.online(cid)}
        return [{"name": m["name"], "tribe": m["tribe"], "gender": m["gender"], "look": m["look"], "trade": m["trade"],
                 "online": m["uid"] in here, "out": m["uid"] in out, "head": m["uid"] in here and m["uid"] == self.heads.get(cid), **dict(zip(("n", "mates", "b", "id"), players.get(m["uid"], (1, [], 0, ""))))}
                for m in sorted(self.caravan(cid)["members"], key=lambda m: (m["uid"] not in here, -m["seen"]))]

    def new_progress(self, cid, got, client):
        copy = self.caravan(cid)
        copy.update(got)
        for c in self.online(cid):
            if c is not client:
                c.send({"ev": "progress", "copy": copy})
        self.announce(cid)

    def announce(self, cid):
        self.on_change()
        levels = {}
        for c in sorted(self.travelling.get(cid, []), key=lambda c: c.since):
            if c.area and c.level and not on_map(c.area):
                levels.setdefault(c.area.split("/")[0], c.level)
        message = {"ev": "members", "members": self.members(cid), "caravan": self.summary(cid), "levels": list(levels.items())}
        for c in self.online(cid):
            c.send(message)

    def need_joined(self, client):
        if client.caravan is None:
            raise Refused("Join a caravan first.")
        return client.caravan

    def leave(self, client, gone="left"):
        if client.caravan is not None:
            self.on_leave(client)
            self.record("leave", f"{gone} after {span(time.time() - client.joined)}", client)
        self.stop_choosing(client)
        cid, client.caravan = client.caravan, None
        client.area = client.at = client.saw = client.place = client.mapped = ""
        client.cart = None
        client.parts, client.hp = set(), {}
        if cid is None:
            return
        out = self.travelling.get(cid, [])
        if client in out:
            if gone in LOST:
                self.kept.setdefault(cid, {})[client.uid] = (client.places(), time.monotonic() + RETURN, client.host)
            out.remove(client)
            if not out:
                del self.travelling[cid]
        if self.heads.get(cid) == client.uid:
            rest = self.travelling.get(cid) or sorted(self.online(cid), key=lambda c: c.joined)
            self.heads.pop(cid)
            self.dropped.pop(cid, None)
            if rest:
                self.heads[cid] = rest[0].uid
                if gone in LOST:
                    self.dropped[cid] = client.uid
        for m in self.caravans[cid]["members"]:
            if m["uid"] == client.uid:
                m["seen"] = int(time.time())
        if not self.online(cid):
            self.empty[cid] = time.monotonic()
        self.announce(cid)

    def check_guessing(self, host):
        recent = [t for t in self.failures.get(host, []) if time.time() - t < 300]
        self.failures[host] = recent
        if len(recent) >= 10:
            raise Refused("Too many wrong passwords. Wait a few minutes.")

    def greet(self, client, m):
        """The first message has to be "status" with the server version the game is made for. Everybody else hears why not, and is disconnected."""
        theirs = m.get("v")
        if theirs == VERSION and m["op"] == "status":
            client.welcome = True
            return None
        if theirs != VERSION and isinstance(theirs, str) and re.fullmatch(r"\d{1,4}\.\d{1,4}\.\d{1,4}", theirs) and newer(theirs, VERSION):
            why = f"Outdated server. It runs version {VERSION}, and your game is version {theirs}."
        else:
            why = f"Outdated client. This server needs version {VERSION} of the game."
        if m["op"] == "status":                # enough for the list of servers in that game to say so
            return {"ok": True, "name": self.name, "proto": PROTO, "version": VERSION, "build": BUILD, "refused": why}
        return {"ok": False, "error": why}

    async def right_password(self, cid, password, host):
        """For the web page. Wrong tries count together with those made in the game."""
        copy = self.caravan(cid)
        if not copy["key"]:
            return True
        if self.checking >= 8:
            raise Refused("The server is busy. Try again in a moment.")
        self.checking += 1
        try:
            async with self.one_check:                     # one at a time: it is slow on purpose
                self.check_guessing(host)
                key = await asyncio.to_thread(hashlib.pbkdf2_hmac, "sha256", password.encode(), bytes.fromhex(copy["salt"]), 100000)
                if hmac.compare_digest(key, bytes.fromhex(copy["key"])):
                    return True
                self.failures.setdefault(host, []).append(time.time())
                return False
        finally:
            self.checking -= 1

    # ---- requests
    def op_status(self, client, m):
        return {"name": self.name, "proto": PROTO, "version": VERSION, "build": BUILD, "max": self.max_players,
                "players": sum(1 for c in self.clients if c.caravan),
                "caravans": len({c.caravan for c in self.clients if c.caravan})}

    def op_ping(self, client, m):
        return {}

    def op_list(self, client, m):
        rows = [self.summary(cid) for cid in {c.caravan for c in self.clients if c.caravan}]
        rows.sort(key=lambda r: (-r["online"], -r["played"]))
        return {"caravans": rows}

    def op_challenge(self, client, m):
        copy, cid = self.caravan(m.get("id")), m["id"]
        nonce = secrets.token_hex(16)
        client.nonces = {cid: nonce}
        return {"salt": copy["salt"], "nonce": nonce}

    def op_open(self, client, m):
        """Bring a caravan here from a member's copy, unless it is here already."""
        copy = clean(m.get("copy"))
        cid = door_of(copy["id"])
        if cid not in self.caravans:
            if len(self.caravans) >= self.max_caravans:
                raise Refused("This server has no room for more caravans.")
            self.created = {h: t for h, t in self.created.items() if time.time() - t[-1] < 3600}
            times = [t for t in self.created.get(client.host, []) if time.time() - t < 3600]
            if len(times) >= NEW_PER_HOST and client.host not in HERE:
                raise Refused("Too many new caravans. Try again later.")
            self.created[client.host] = times + [time.time()]
            self.caravans[cid] = copy
            self.empty[cid] = time.monotonic()
            self.record("caravan", "opened the caravan", client, cid)
        client.brought = cid, {k: copy[k] for k in PROGRESS + tuple(k for k in RULES if k in m["copy"])}      # an older game leaves the options out
        return {"id": cid}

    def let_in(self, client, copy, cid, proof, who=""):
        """Whether the client has shown that it knows the password; False: it has not tried."""
        if not copy["key"]:
            return True
        self.check_guessing(client.host)
        nonce = client.nonces.pop(cid, None)
        good = nonce and hmac.new(bytes.fromhex(copy["key"]), bytes.fromhex(nonce), hashlib.sha256).hexdigest()
        if good and isinstance(proof, str) and hmac.compare_digest(good.encode(), proof.encode()):
            return True
        if proof:
            self.failures.setdefault(client.host, []).append(time.time())
            self.record("server", "gave a wrong password", client, cid, who)
            raise Refused("That password is not right.")
        return False

    def op_hold(self, client, m):
        """Keeps a place while the player chooses a character for this caravan. Without a caravan: not any more."""
        cid = m.get("id")
        if client.caravan is not None or not isinstance(cid, str) or not re.fullmatch("[0-9a-f]{16}", cid):
            self.stop_choosing(client)
            return {}
        copy = self.caravans.get(cid)                 # may not be open yet: a member brings it along on joining
        if copy and not self.let_in(client, copy, cid, m.get("proof")):
            return {"password": True}
        if copy:
            self.need_room(cid, 1, client)
        if client.wants and client.wants[0] != cid:
            self.stop_choosing(client)
        client.wants = (cid, time.monotonic())
        if copy:
            self.announce(cid)
        return {}

    def op_places(self, client, m):
        """So many players, whoever is choosing a character included, are about to be on this PC."""
        cid, n = self.need_joined(client), m.get("n")
        if type(n) is not int or not 1 <= n <= PARTY:
            raise Refused("The number of players is not valid.")
        if n > client.places():
            self.need_room(cid, n, client)
        client.grant = (n, time.monotonic() + GRANT)
        self.announce(cid)
        return {}

    def op_join(self, client, m):
        copy, cid = self.caravan(m.get("id")), m["id"]
        who = member(m.get("member"))
        players = m.get("n") if type(m.get("n")) is int and 1 <= m.get("n") <= PARTY else 1       # more after a lost connection
        if not self.let_in(client, copy, cid, m.get("proof"), who["name"]):
            return {"password": True, "joined": False}
        known = next((o for o in copy["members"] if o["uid"] == who["uid"]), None)
        if known is None and len(copy["members"]) >= MAX_MEMBERS:
            raise Refused("This caravan is full: it has no room for more members.")
        self.need_room(cid, players, client, who["uid"])
        if client.caravan is None and sum(1 for c in self.clients if c.caravan) >= self.max_players:
            raise Refused("This server is full.")
        for other in self.online(cid):
            if other.uid == who["uid"] and other is not client:   # a dropped connection that has not timed out yet
                other.send({"ev": "bye", "why": "This character joined from somewhere else."})
                self.leave(other, "was replaced by a newer connection")
                other.close()
        self.leave(client)
        if known is None:
            copy["members"].append(known := {})
        known.update(who, seen=int(time.time()))
        door, brought = client.brought
        client.brought = None, {}
        if not self.online(cid):
            self.heads[cid] = who["uid"]
            if door == cid:                                   # what is remembered here may be somebody else's
                copy.update(brought)
        elif self.dropped.get(cid) == who["uid"] and not self.travelling.get(cid):
            self.heads[cid] = self.dropped.pop(cid)
        client.caravan, client.uid, client.name = cid, who["uid"], who["name"]
        client.joined = time.time()
        client.players = client.size = players
        client.mates, client.ready, client.over, client.grant = [], 0, False, (0, 0.0)
        self.kept.get(cid, {}).pop(client.uid, None)
        self.empty.pop(cid, None)
        self.record("join", "joined", client)
        self.on_join(client)
        reply = {"joined": True, "me": client.id, "caravan": self.summary(cid), "members": self.members(cid), "copy": copy}
        for other in self.online(cid):
            if other is not client:
                other.send({"ev": "members", "members": reply["members"], "caravan": reply["caravan"]})
        return reply

    def op_leave(self, client, m):
        self.leave(client)
        return {}

    def op_setout(self, client, m):
        cid = self.need_joined(client)
        out = self.travelling.setdefault(cid, [])
        if client not in out:
            if client.over:
                raise Refused(f"This caravan is for {self.caravans[cid]['limit']} players, and there are more now.")
            if not out and self.heads[cid] != client.uid:
                raise Refused(f"{self.head(cid).name} is the host and sets out first.")
            out.append(client)
            if self.heads[cid] == client.uid:
                self.dropped.pop(cid, None)
            self.record("area", "set out", client)
        self.announce(cid)
        return {"leads": out[0] is client, "copy": self.caravan(cid)}

    def op_rules(self, client, m):
        """The host changes the caravan's options, in camp or on the way. Everybody hears it at once."""
        cid = self.need_joined(client)
        if self.heads.get(cid) != client.uid:
            head = self.head(cid)
            raise Refused(f"Only the host{f', {head.name},' if head else ''} can change the caravan's options.")
        copy = self.caravan(cid)
        new = rules({**{k: copy[k] for k in RULES}, **{k: m[k] for k in RULES if k in m}})
        if new["limit"] < copy["limit"] and new["limit"] < self.taken(cid):
            raise Refused(f"There are {self.taken(cid)} players in the caravan now.")
        if any(copy[k] != new[k] for k in RULES):
            copy.update(new)
            self.record("caravan", "changed the caravan's options", client)
            self.announce(cid)
        return {}

    def op_replace(self, client, m):
        """Games before build 10 could bring their own version while everybody was in camp."""
        self.need_joined(client)
        raise Refused("The caravan goes on with the host's progress. To play yours, open the caravan first.")

    def op_save(self, client, m):
        cid = self.need_joined(client)
        copy = self.caravan(cid)
        out = self.travelling.setdefault(cid, [])
        if client not in out and (out or self.heads[cid] == client.uid):
            out.append(client)             # a save after a dropped connection
        if self.heads[cid] != client.uid:           # one world, one keeper: the others' characters are safe on their own PCs
            return {"kept": False, "leader": self.head(cid).name}
        got = progress(m)
        if copy["stamp"] and copy["stamp"] != got["stamp"] and copy["stamp"] not in got["history"]:
            raise Refused("The caravan moved on without you. Your version is kept on this PC; to play it, open the caravan first.")
        self.new_progress(cid, got, client)
        self.record("save", f"saved (year {got['year']})", client)
        return {"kept": True}

    # ---- who is where; neither is answered
    def op_at(self, client, m):
        cid = client.caravan
        if cid is None:
            return None
        changed = False
        room = max(1, self.caravans[cid]["limit"] - self.taken(cid, client))
        if "w" in m:
            try:
                mates = companions(m["w"])
            except Refused:
                return None
            ready = m.get("b") if type(m.get("b")) is int and 0 <= m.get("b") <= 3 and client.players < room else 0
            changed = (mates, ready) != (client.mates, client.ready)
            client.mates, client.ready = mates, ready
        if client not in self.travelling.get(cid, []):      # in camp: who is ready on this PC
            n = m.get("n")
            if type(n) is int and 1 <= n <= 4:
                client.over, n = n > room, min(n, room)
                changed = changed or n != client.players
                client.players = client.size = n
            if changed:
                self.announce(cid)
            return None
        area, people = m.get("a"), m.get("p")
        if not isinstance(area, str) or len(area) > 32 or not isinstance(people, list) or len(people) > 4:
            return None
        if type(m.get("t")) is not int or not passable(m["t"]) or not passable(people):
            return None
        people = people[:room]
        # How many play on this PC, and for how many the level was filled with monsters: whoever comes later needs the same.
        players, level = (m.get(k) if type(m.get(k)) is int and 0 <= m.get(k) <= 4 else 0 for k in ("n", "s"))
        players = min(max(1, players), room)
        if (max(1, players), level) != (client.players, client.level):
            client.players, client.level = max(1, players), level
            changed = changed or bool(area and area == client.area)
        if changed:
            self.announce(cid)
        self.arrive(client, area)
        self.falls(client, people)
        if not area or area != client.area:
            moved = area.split("/")[0] != client.area.split("/")[0]
            client.area, client.since, client.saw, client.mapped = area, time.monotonic(), "", ""
            if moved:                      # friends in camp can follow
                self.announce(cid)
        client.size = max(1, len(people), client.players)
        if on_map(area):
            client.cart = cart(m.get("m")) or client.cart
        entry = json.dumps({"id": client.id, "c": cid, "t": m.get("t"), "p": people}, separators=(",", ":"))
        client.at = entry if area and people and len(entry) <= MAX_AT else ""
        return None

    def op_tell(self, client, m):
        """Something that happened, for everybody of the same caravan in the same scene."""
        what = m.get("m")
        if client.caravan and isinstance(what, dict) and client in self.travelling.get(client.caravan, []):
            prizes = what.get("pz")                # games before build 8 of the server only say it when friends are there
            if what.get("L") == "done" or (isinstance(prizes, dict) and prizes.get("r") is True):
                self.complete(client)
        if client.caravan and client.area and isinstance(what, dict) and passable(what) and len(json.dumps(what)) <= MAX_TELL:
            for c in self.online(client.caravan):
                if c is not client and c.area == client.area:
                    c.send({"ev": "told", "from": client.id, "m": what})
        return None

    def host_of(self, cid, area, here):
        """Whose PC decides in this area: the caravan's host, unless a friend was here well before them."""
        out = self.travelling.get(cid, [])
        now = time.monotonic()
        best = min(here, key=lambda c: (out.index(c) if c in out else len(out), c.since))
        if not on_map(area):
            before = self.hosts.get((cid, area))
            if before in here:
                if best.since - before.since > HOST_GRACE:
                    best = before
            else:                                      # the host has left: somebody who knows what happened here
                old = [c for c in here if now - c.since > HOST_GRACE]
                if old and best not in old:
                    best = min(old, key=lambda c: c.since)
        self.hosts[cid, area] = best
        return best

    def split(self, area, parties):
        """Groups of at most CROWD characters. A caravan is never torn apart: its members share what happens."""
        size = {cid: sum(c.size for c in friends) for cid, friends in parties.items()}
        placed = self.groups.setdefault(area, {})      # caravan -> group, the longest here first
        for cid in [cid for cid in placed if cid not in parties]:
            del placed[cid]
        load = {}
        for cid, group in list(placed.items()):        # a caravan has grown: the latest to come make room
            if group in load and load[group] + size[cid] > CROWD:
                del placed[cid]
            else:
                load[group] = load.get(group, 0) + size[cid]
        for cid in parties:
            if cid not in placed:
                room = [g for g in load if load[g] + size[cid] <= CROWD]
                group = max(room, key=lambda g: (load[g], -g)) if room else next(g for g in range(len(load) + 1) if g not in load)
                placed[cid] = group
                load[group] = load.get(group, 0) + size[cid]
        if len(load) > 1:                              # two groups that have emptied out become one
            few, more = sorted(load, key=lambda g: (load[g], -g))[:2]
            if load[few] + load[more] <= CROWD * 3 // 4:
                for cid in placed:
                    if placed[cid] == few:
                        placed[cid] = more
        return placed

    def tick(self):
        areas = {}
        for c in self.clients:
            if c.area:
                areas.setdefault(c.area, []).append(c)
        self.hosts = {k: c for k, c in self.hosts.items() if c.area == k[1] and c.caravan == k[0]}
        self.groups = {a: g for a, g in self.groups.items() if a in areas}
        for area, people in areas.items():
            hosts, here = {}, {}
            for c in people:
                here.setdefault(c.caravan, []).append(c)
            for cid, friends in here.items():
                hosts[cid] = self.host_of(cid, area, friends)
            groups = self.split(area, here)
            around = {}
            for c in people:
                around.setdefault(groups[c.caravan], []).append(c)
            for c in people:
                others = ",".join(o.at for o in around[groups[c.caravan]] if o is not c and o.at)
                host = hosts[c.caravan]
                line = '{"ev":"seen","a":%s,"me":"%s","host":"%s","hn":%s,"n":%d,"p":[%s]}\n' % (
                    json.dumps(area), c.id, host.id, json.dumps(host.name), len(here[c.caravan]), others)
                if line != c.saw and c.send_text(line):
                    c.saw = line

    def journeys(self):
        """For the world map: the caravans on their way, and how many play in each place. A caravan is where its host is."""
        rows, here = [], {}
        for cid, out in self.travelling.items():
            for c in out:
                if c.place and not on_map(c.place):
                    scene = plain(c.place, 15)
                    here[scene] = here.get(scene, 0) + c.size
            lead = next((c for c in out if c.place), None)
            at = next((c.cart for c in out if c.cart), None)
            if lead and (at or not on_map(lead.place)):
                rows.append({"c": cid, "n": self.caravans[cid]["name"], "w": "" if on_map(lead.place) else plain(lead.place, 15), "m": at or []})
        return rows, here

    def tell_map(self):
        watching = [c for c in self.clients if c.caravan and on_map(c.area)]
        if not watching:
            return
        rows, here = self.journeys()
        counts = json.dumps(here, separators=(",", ":"))
        for c in watching:
            others = [r for r in rows if r["c"] != c.caravan]
            if len(others) > MAP_MOST:
                mine = c.cart or [0, 0, 0]
                others.sort(key=lambda r: math.dist(r["m"][:3], mine[:3]) if r["m"] else math.inf)
            line = '{"ev":"map","c":%s,"h":%s}\n' % (json.dumps(others[:MAP_MOST], separators=(",", ":")), counts)
            if line != c.mapped and c.send_text(line):
                c.mapped = line

    async def run(self):
        ticks = 0
        while True:
            await asyncio.sleep(TICK)
            try:
                for cid in [cid for cid, t in self.empty.items() if time.monotonic() - t > HOLD]:
                    self.record("caravan", "closed; nobody came back", cid=cid)
                    del self.empty[cid], self.caravans[cid]
                    self.completed.pop(cid, None)
                    self.kept.pop(cid, None)
                self.expire()
                if len(self.news) > 1000:
                    self.news = {h: n for h, n in self.news.items() if time.monotonic() - n[1] < NEWS_BURST * NEWS_PACE}
                self.tick()
                ticks += 1
                if ticks % MAP_TICKS == 0:
                    self.tell_map()
            except Exception as e:         # keep the others moving whatever happens
                log(f"internal error {type(e).__name__}: {e}")

    # ---- connection
    async def serve(self, reader, writer):
        if len(self.clients) >= self.max_players * 4 + 16:
            writer.close()
            return
        client = Client(writer)
        if client.host not in HERE and sum(c.host == client.host for c in self.clients) >= PER_HOST:
            writer.close()
            return
        self.clients.add(client)
        banned = self.banned(client.host)
        try:
            while True:
                line = await asyncio.wait_for(reader.readline(), IDLE_SECONDS)
                if writer.is_closing():       # what a player sent before being disconnected does not count
                    break
                if not line:
                    client.gone = "quit the game"
                    break
                try:
                    message = read(line)
                    handler = getattr(self, "op_" + message["op"]) if re.fullmatch("[a-z]+", message["op"]) else None
                except (ValueError, KeyError, TypeError, AttributeError, RecursionError):
                    break                     # not one of our clients
                if banned:
                    client.send(dict({"ok": False, "error": BANNED}, **({"n": message["n"]} if "n" in message else {})))
                    break
                if not client.welcome and (reply := self.greet(client, message)):
                    client.gone = "was refused: another version"
                    client.send(dict(reply, **({"n": message["n"]} if "n" in message else {})))
                    break
                try:
                    reply = handler(client, message)
                    if reply is None:
                        continue
                    reply = dict(reply, ok=True)
                except Refused as e:
                    reply = {"ok": False, "error": str(e)}
                if "n" in message:
                    reply["n"] = message["n"]
                client.send(reply)
                await asyncio.wait_for(writer.drain(), IDLE_SECONDS)
        except asyncio.TimeoutError:
            client.gone = "stopped answering and was taken out"
        except (ConnectionError, ValueError, asyncio.LimitOverrunError):
            pass
        except Exception as e:                # one bad request must not take the server down
            log(f"{client.host}: internal error {type(e).__name__}: {e}")
        finally:
            self.clients.discard(client)
            self.leave(client, client.gone)
            client.close()


def log(line):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), line, flush=True)


async def main(args):
    server = Server(args.name, args.players, args.caravans)
    listener = await asyncio.start_server(server.serve, args.host or None, args.port, limit=MAX_LINE)
    if args.admin_port:
        sys.path.append(os.path.dirname(os.path.abspath(__file__)))
        import admin_web
        await admin_web.start(server, sys.modules[__name__], args)
    if args.public_port:
        sys.path.append(os.path.dirname(os.path.abspath(__file__)))
        import public_web
        await public_web.start(server, sys.modules[__name__], args)
    server.record("server", f"'{args.name}' {VERSION} is listening on port {args.port}")
    ticking = asyncio.create_task(server.run())
    async with listener:
        await listener.serve_forever()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Caravan server for the FFCC PC port")
    ap.add_argument("--name", default="Caravan Server", help="name shown in the game (default: Caravan Server)")
    ap.add_argument("--host", default="", help="address to listen on (default: all)")
    ap.add_argument("--port", type=int, default=27440)
    ap.add_argument("--players", type=int, default=128, help="most players at once")
    ap.add_argument("--caravans", type=int, default=200, help="most caravans at once")
    ap.add_argument("--admin-port", type=int, default=0, help="serve the admin's web page on this port (default: no page, and nothing is stored)")
    ap.add_argument("--admin-host", default="127.0.0.1", help="address of the page (default: this machine only, for a proxy with HTTPS)")
    ap.add_argument("--public-port", type=int, default=0, help="serve a page for everybody on this port: the open caravans and how many play (default: no page)")
    ap.add_argument("--public-host", default="127.0.0.1", help="address of that page (default: this machine only, for a proxy with HTTPS)")
    ap.add_argument("--public-others", default="", metavar="URLS", help="the same page of other servers, whose caravans that page shows as well: https://a.example.org,https://b.example.org, or @ and a file like the game's servers.txt")
    ap.add_argument("--data", default=os.environ.get("STATE_DIRECTORY") or "caravan-data", help="folder for the log, the bans and the admin's login")
    ap.add_argument("--keep-days", type=int, default=90, help="how long the log is kept (default: 90 days)")
    a = ap.parse_args()
    try:
        asyncio.run(main(a))
    except KeyboardInterrupt:
        pass
