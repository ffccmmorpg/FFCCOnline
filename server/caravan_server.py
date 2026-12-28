#!/usr/bin/env python3
"""Caravan server for the FFCC PC port: a meeting place for caravans, and who is around in each scene.

    python caravan_server.py                         listen on every address, port 27440
    python caravan_server.py --name "Moonbase" --port 27440

Needs Python 3.8 or newer and nothing else. It never needs or sees game files, and it stores nothing: every member's
PC keeps a copy of the caravan (its "copy": name, crest, password key, members, progress). Whoever wants to play opens
the caravan here with theirs; the list shows the caravans that somebody is with right now.

Protocol 2: one JSON object per line over TCP. Requests carry "op" and are answered in order with "ok";
pushed notices carry "ev" instead. Passwords never travel: the client derives a key with PBKDF2 and proves
that it has it by answering a one-time challenge (join); members have the key in their copy.

A caravan's real id is a secret of its members. Others know it by its "door", a hash of the id, so that nobody can
open somebody else's caravan with a made-up copy.

Every save has a random "stamp", and a copy lists the stamps of the saves before it. A save is taken in when it
continues the one the caravan is at; everybody in the caravan then gets the new copy.

Travellers send "at" (their scene and what their characters look like right now) and "tell" (something that just
happened) without waiting for an answer. Everyone in the same scene gets a "seen" notice about twelve times a second.
"""
import argparse, asyncio, base64, binascii, hashlib, hmac, ipaddress, json, math, re, secrets, time

PROTO = 2
MAX_LINE = 256 * 1024
MAX_SAVE = 64 * 1024
MAX_MEMBERS = 64
MAX_HISTORY = 1000       # stamps of earlier saves in a copy
HOLD = 600               # seconds a caravan stays here after its last member has gone
IDLE_SECONDS = 25          # clients ping every 8 s; a silent one must not keep the monsters frozen for its friends
BUILD = "7"
TICK = 0.08
MAX_AT = 2048             # bytes of one "at"
HOST_GRACE = 15           # seconds: a leader who comes later than this does not take over an area
MAX_TELL = 16 * 1024
MAX_DEPTH = 8             # lists within lists that are passed on; the clients read 16 deep
GOODBYE = 5               # seconds a closing connection has to take in what is waiting for it
CROWD = 16                # characters who see each other in one place; more are split into groups
PER_HOST = 16             # connections from one address, so that nobody can take every place
NEW_PER_HOST = 60         # caravans one address may open in an hour
HERE = ("127.0.0.1", "::1")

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


def on_map(area):
    return area.split("/")[0] == "world"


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


def clean(m):
    """A caravan's copy as a client sent it, with nothing in it that does not belong there."""
    if not isinstance(m, dict) or not isinstance(m.get("members"), list) or len(m["members"]) > MAX_MEMBERS:
        raise Refused("The caravan is damaged.")
    locked = bool(m.get("key"))
    out = {"id": hexed(m.get("id"), 16, "The caravan"), "name": text(m.get("name"), 1, 14, "The caravan's name"),
           "crest": number(m.get("crest"), 3, "The crest"),
           "prizes": number(m.get("prizes", 0), 1, "The rule for prizes"),      # 0: one ring for everybody, 1: shared
           "salt": hexed(m.get("salt"), 16, "The password") if locked else "",
           "key": hexed(m.get("key"), 32, "The password") if locked else "",
           "members": [dict(member(o), seen=number(o.get("seen"), 1 << 40, "The date")) for o in m["members"]]}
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
        self.size = 1                    # characters on this PC
        self.players = 1                 # the same, on the map too
        self.mates = []                  # who the others are, from the camp
        self.ready = 0                   # 1 to 3: that player is still choosing a character
        self.level = 0                   # for how many the level was filled with monsters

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
        self.travelling = {}     # door -> [Client]; the first one leads and stores the world's progress
        self.failures = {}       # host -> [times of wrong passwords]
        self.created = {}        # host -> [times of opened caravans]
        self.hosts = {}          # (door, area) -> the Client whose PC decides there

    # ---- helpers
    def caravan(self, cid):
        copy = self.caravans.get(cid) if isinstance(cid, str) else None
        if copy is None:
            raise Refused("Nobody is with that caravan any more.")
        return copy

    def online(self, cid):
        return [c for c in self.clients if c.caravan == cid]

    def summary(self, cid):
        copy, out = self.caravan(cid), self.travelling.get(cid, [])
        return {"id": cid, "name": copy["name"], "crest": copy["crest"], "prizes": copy["prizes"], "locked": bool(copy["key"]),
                "online": len(self.online(cid)), "members": len(copy["members"]), "year": copy["year"],
                "played": copy["played"], "out": out[0].name if out else "", "party": len(out),
                "where": next((c.area.split("/")[0] for c in out if c.area and not on_map(c.area)), "")}

    def members(self, cid):
        here = {c.uid for c in self.online(cid)}
        out = {c.uid for c in self.travelling.get(cid, [])}
        players = {c.uid: (c.players, c.mates, c.ready) for c in self.online(cid)}
        return [{"name": m["name"], "tribe": m["tribe"], "gender": m["gender"], "look": m["look"], "trade": m["trade"],
                 "online": m["uid"] in here, "out": m["uid"] in out, **dict(zip(("n", "mates", "b"), players.get(m["uid"], (1, [], 0))))}
                for m in sorted(self.caravan(cid)["members"], key=lambda m: (m["uid"] not in here, -m["seen"]))]

    def new_progress(self, cid, got, client):
        copy = self.caravan(cid)
        copy.update(got)
        for c in self.online(cid):
            if c is not client:
                c.send({"ev": "progress", "copy": copy})
        self.announce(cid)

    def announce(self, cid):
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

    def leave(self, client):
        cid, client.caravan = client.caravan, None
        client.area = client.at = client.saw = ""
        if cid is None:
            return
        out = self.travelling.get(cid, [])
        if client in out:
            out.remove(client)
            if not out:
                del self.travelling[cid]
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

    # ---- requests
    def op_status(self, client, m):
        return {"name": self.name, "proto": PROTO, "build": BUILD, "max": self.max_players,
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
            log(f"{client.host} opened caravan '{copy['name']}' ({cid})")
        return {"id": cid}

    def op_join(self, client, m):
        copy, cid = self.caravan(m.get("id")), m["id"]
        who = member(m.get("member"))
        if copy["key"]:
            self.check_guessing(client.host)
            nonce = client.nonces.pop(cid, None)
            proof = m.get("proof")
            good = nonce and hmac.new(bytes.fromhex(copy["key"]), bytes.fromhex(nonce), hashlib.sha256).hexdigest()
            if not good or not isinstance(proof, str) or not hmac.compare_digest(good.encode(), proof.encode()):
                if proof:
                    self.failures.setdefault(client.host, []).append(time.time())
                    raise Refused("That password is not right.")
                return {"password": True, "joined": False}
        known = next((o for o in copy["members"] if o["uid"] == who["uid"]), None)
        if known is None and len(copy["members"]) >= MAX_MEMBERS:
            raise Refused("This caravan is full.")
        if client.caravan is None and sum(1 for c in self.clients if c.caravan) >= self.max_players:
            raise Refused("This server is full.")
        for other in self.online(cid):
            if other.uid == who["uid"] and other is not client:   # a dropped connection that has not timed out yet
                other.send({"ev": "bye", "why": "This character joined from somewhere else."})
                self.leave(other)
                other.close()
        self.leave(client)
        if known is None:
            copy["members"].append(known := {})
        known.update(who, seen=int(time.time()))
        client.caravan, client.uid, client.name = cid, who["uid"], who["name"]
        self.empty.pop(cid, None)
        log(f"{client.host} {client.name} joined '{copy['name']}'")
        reply = {"joined": True, "caravan": self.summary(cid), "members": self.members(cid), "copy": copy}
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
            if sum(c.size for c in out) >= CROWD:
                raise Refused(f"{CROWD} are already out with this caravan.")
            out.append(client)
        self.announce(cid)
        return {"leads": out[0] is client, "copy": self.caravan(cid)}

    def op_replace(self, client, m):
        """A member's copy in place of the one the caravan was opened with; the member has decided that."""
        cid = self.need_joined(client)
        copy = clean(m.get("copy"))
        if door_of(copy["id"]) != cid:
            raise Refused("That is another caravan.")
        out = [c for c in self.travelling.get(cid, []) if c is not client]
        if out:
            raise Refused(f"{out[0].name} is travelling with the caravan right now.")
        self.new_progress(cid, {k: copy[k] for k in ("stamp", "history", "data", "year", "played")}, client)
        log(f"{client.name} brought another version of '{copy['name']}'")
        return {}

    def op_save(self, client, m):
        cid = self.need_joined(client)
        copy = self.caravan(cid)
        out = self.travelling.setdefault(cid, [])
        if client not in out:
            out.append(client)             # a save after a dropped connection
        if out[0] is not client:           # one world, one keeper: the others' characters are safe on their own PCs
            return {"kept": False, "leader": out[0].name}
        got = progress(m)
        if copy["stamp"] and copy["stamp"] != got["stamp"] and copy["stamp"] not in got["history"]:
            raise Refused("The caravan moved on without you. Your version is kept on this PC, and you can choose next time.")
        self.new_progress(cid, got, client)
        log(f"{client.name} saved '{copy['name']}' (year {got['year']})")
        return {"kept": True}

    # ---- who is where; neither is answered
    def op_at(self, client, m):
        cid = client.caravan
        if cid is None:
            return None
        changed = False
        if "w" in m:
            try:
                mates = companions(m["w"])
            except Refused:
                return None
            ready = m.get("b") if type(m.get("b")) is int and 0 <= m.get("b") <= 3 else 0
            changed = (mates, ready) != (client.mates, client.ready)
            client.mates, client.ready = mates, ready
        if client not in self.travelling.get(cid, []):      # in camp: who is ready on this PC
            n = m.get("n")
            if type(n) is int and 1 <= n <= 4 and n != client.players:
                client.players = client.size = n
                changed = True
            if changed:
                self.announce(cid)
            return None
        area, people = m.get("a"), m.get("p")
        if not isinstance(area, str) or len(area) > 32 or not isinstance(people, list) or len(people) > 4:
            return None
        if type(m.get("t")) is not int or not passable(m["t"]) or not passable(people):
            return None
        people = people[:max(1, CROWD - sum(c.size for c in self.travelling[cid] if c is not client))]
        # How many play on this PC, and for how many the level was filled with monsters: whoever comes later needs the same.
        players, level = (m.get(k) if type(m.get(k)) is int and 0 <= m.get(k) <= 4 else 0 for k in ("n", "s"))
        if (max(1, players), level) != (client.players, client.level):
            client.players, client.level = max(1, players), level
            changed = changed or bool(area and area == client.area)
        if changed:
            self.announce(cid)
        if not area or area != client.area:
            moved = area.split("/")[0] != client.area.split("/")[0]
            client.area, client.since, client.saw = area, time.monotonic(), ""
            if moved:                      # friends in camp can follow
                self.announce(cid)
        client.size = max(1, len(people), client.players)
        entry = json.dumps({"id": client.id, "c": cid, "t": m.get("t"), "p": people}, separators=(",", ":"))
        client.at = entry if area and people and len(entry) <= MAX_AT else ""
        return None

    def op_tell(self, client, m):
        """Something that happened, for everybody of the same caravan in the same scene."""
        what = m.get("m")
        if client.caravan and client.area and isinstance(what, dict) and passable(what) and len(json.dumps(what)) <= MAX_TELL:
            for c in self.online(client.caravan):
                if c is not client and c.area == client.area:
                    c.send({"ev": "told", "from": client.id, "m": what})
        return None

    def host_of(self, cid, area, here):
        """Whose PC decides in this area: the caravan's leader, unless a friend was here well before them."""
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

    async def run(self):
        while True:
            await asyncio.sleep(TICK)
            try:
                for cid in [cid for cid, t in self.empty.items() if time.monotonic() - t > HOLD]:
                    del self.empty[cid], self.caravans[cid]
                self.tick()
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
        try:
            while True:
                line = await asyncio.wait_for(reader.readline(), IDLE_SECONDS)
                if not line:
                    break
                try:
                    message = read(line)
                    handler = getattr(self, "op_" + message["op"]) if re.fullmatch("[a-z]+", message["op"]) else None
                except (ValueError, KeyError, TypeError, AttributeError, RecursionError):
                    break                     # not one of our clients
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
        except (asyncio.TimeoutError, ConnectionError, ValueError, asyncio.LimitOverrunError):
            pass
        except Exception as e:                # one bad request must not take the server down
            log(f"{client.host}: internal error {type(e).__name__}: {e}")
        finally:
            self.clients.discard(client)
            self.leave(client)
            client.close()


def log(line):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), line, flush=True)


async def main(args):
    server = Server(args.name, args.players, args.caravans)
    listener = await asyncio.start_server(server.serve, args.host or None, args.port, limit=MAX_LINE)
    log(f"'{args.name}' is listening on port {args.port}")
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
    a = ap.parse_args()
    try:
        asyncio.run(main(a))
    except KeyboardInterrupt:
        pass
