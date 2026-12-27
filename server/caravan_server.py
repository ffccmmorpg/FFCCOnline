#!/usr/bin/env python3
"""Caravan server for the FFCC PC port: keeps shared caravans and tells players who is around.

    python caravan_server.py                         listen on every address, port 27440
    python caravan_server.py --name "Moonbase" --port 27440 --db caravans.db
    python caravan_server.py --list                  show stored caravans
    python caravan_server.py --delete ID             remove a caravan for good

Needs Python 3.8 or newer and nothing else. It never needs or sees game files: a caravan's progress is an
opaque block of save data, and characters stay on the players' own PCs.

Protocol 1: one JSON object per line over TCP. Requests carry "op" and are answered in order with "ok";
pushed notices carry "ev" instead. Passwords never travel: the client derives a key with PBKDF2 and proves
that it has it by answering a one-time challenge (join), or stores the key (create).

Travellers send "at" (their scene and what their characters look like right now) and "tell" (something that just
happened) without waiting for an answer. Everyone in the same scene gets a "seen" notice about twelve times a second.
"""
import argparse, asyncio, base64, binascii, hashlib, hmac, json, re, secrets, sqlite3, sys, time

PROTO = 1
MAX_LINE = 256 * 1024
MAX_SAVE = 64 * 1024
MAX_MEMBERS = 64
BACKUPS = 10
IDLE_SECONDS = 25          # clients ping every 8 s; a silent one must not keep the monsters frozen for its friends
BUILD = "2"
TICK = 0.08
MAX_AT = 2048             # bytes of one "at"
HOST_GRACE = 15           # seconds: a leader who comes later than this does not take over an area
MAX_TELL = 16 * 1024
CROWD = 16                # characters who see each other in one place; more are split into groups
PER_HOST = 16             # connections from one address, so that nobody can take every place
NEW_PER_HOST = 10         # caravans one address may create in an hour
HERE = ("127.0.0.1", "::1")

SCHEMA = """
CREATE TABLE IF NOT EXISTS caravans(
  id TEXT PRIMARY KEY, name TEXT NOT NULL, crest INTEGER NOT NULL, salt TEXT NOT NULL, key TEXT NOT NULL,
  created INTEGER NOT NULL, played INTEGER NOT NULL, year INTEGER NOT NULL DEFAULT 1, rev INTEGER NOT NULL DEFAULT 0);
CREATE UNIQUE INDEX IF NOT EXISTS caravan_name ON caravans(name COLLATE NOCASE);
CREATE TABLE IF NOT EXISTS members(
  caravan TEXT NOT NULL REFERENCES caravans(id) ON DELETE CASCADE, uid TEXT NOT NULL, token TEXT NOT NULL,
  name TEXT NOT NULL, tribe INTEGER NOT NULL, gender INTEGER NOT NULL, look INTEGER NOT NULL, trade INTEGER NOT NULL,
  seen INTEGER NOT NULL, PRIMARY KEY(caravan, uid));
CREATE TABLE IF NOT EXISTS saves(
  caravan TEXT NOT NULL REFERENCES caravans(id) ON DELETE CASCADE, rev INTEGER NOT NULL, data BLOB NOT NULL,
  author TEXT NOT NULL, time INTEGER NOT NULL, PRIMARY KEY(caravan, rev));
"""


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


def on_map(area):
    return area.split("/")[0] == "world"


class Client:
    def __init__(self, writer):
        self.writer = writer
        self.host = (writer.get_extra_info("peername") or ("?",))[0]
        self.caravan = None      # id, once joined
        self.uid = None
        self.name = None
        self.nonces = {}
        self.id = secrets.token_hex(4)   # what other players know this connection by; uid stays private
        self.area = ""                   # the scene this player is in, once out
        self.since = 0.0
        self.rev = None                  # the newest progress this player has lived through
        self.at = ""                     # this player's entry in "seen", ready to send
        self.saw = ""
        self.size = 1                    # characters on this PC

    def send_text(self, line):
        # Positions are worthless once late: skip them for a client that cannot keep up.
        if not self.writer.is_closing() and self.writer.transport.get_write_buffer_size() < 64 * 1024:
            self.writer.write(line.encode())

    def send(self, message):
        if not self.writer.is_closing():
            # A client that stops reading must not make the server hoard memory.
            if self.writer.transport.get_write_buffer_size() > 4 * MAX_LINE:
                self.writer.transport.abort()
                return
            self.writer.write(json.dumps(message, separators=(",", ":")).encode() + b"\n")


class Server:
    def __init__(self, db, name, max_players=128, max_caravans=200):
        self.groups = {}                 # area -> which caravans see each other there
        self.name, self.max_players, self.max_caravans = name, max_players, max_caravans
        self.db = sqlite3.connect(db, isolation_level=None)
        self.db.row_factory = sqlite3.Row
        self.db.execute("PRAGMA foreign_keys=ON")
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.executescript(SCHEMA)
        self.clients = set()
        self.travelling = {}     # caravan id -> [Client]; the first one leads and stores the world's progress
        self.failures = {}       # host -> [times of wrong passwords]
        self.created = {}        # host -> [times of new caravans]
        self.hosts = {}          # (caravan id, area) -> the Client whose PC decides there

    # ---- helpers
    def caravan(self, cid):
        row = self.db.execute("SELECT * FROM caravans WHERE id=?", (str(cid),)).fetchone()
        if row is None:
            raise Refused("That caravan no longer exists.")
        return row

    def online(self, cid):
        return [c for c in self.clients if c.caravan == cid]

    def summary(self, row):
        out = self.travelling.get(row["id"], [])
        members = self.db.execute("SELECT COUNT(*) FROM members WHERE caravan=?", (row["id"],)).fetchone()[0]
        return {"id": row["id"], "name": row["name"], "crest": row["crest"], "locked": bool(row["key"]),
                "online": len(self.online(row["id"])), "members": members, "year": row["year"],
                "played": row["played"], "out": out[0].name if out else "", "party": len(out),
                "where": next((c.area.split("/")[0] for c in out if c.area and not on_map(c.area)), "")}

    def members(self, cid):
        here = {c.uid for c in self.online(cid)}
        out = {c.uid for c in self.travelling.get(cid, [])}
        rows = self.db.execute("SELECT * FROM members WHERE caravan=? ORDER BY seen DESC", (cid,)).fetchall()
        return [{"name": r["name"], "tribe": r["tribe"], "gender": r["gender"], "look": r["look"], "trade": r["trade"],
                 "online": r["uid"] in here, "out": r["uid"] in out}
                for r in sorted(rows, key=lambda r: r["uid"] not in here)]

    def announce(self, cid):
        message = {"ev": "members", "members": self.members(cid), "caravan": self.summary(self.caravan(cid))}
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
        self.db.execute("UPDATE members SET seen=? WHERE caravan=? AND uid=?", (int(time.time()), cid, client.uid))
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
                "caravans": self.db.execute("SELECT COUNT(*) FROM caravans").fetchone()[0]}

    def op_ping(self, client, m):
        return {}

    def op_list(self, client, m):
        rows = [self.summary(r) for r in self.db.execute("SELECT * FROM caravans")]
        rows.sort(key=lambda r: (-r["online"], -r["played"]))
        return {"caravans": rows}

    def op_challenge(self, client, m):
        row = self.caravan(m.get("id"))
        nonce = secrets.token_hex(16)
        client.nonces = {row["id"]: nonce}
        return {"salt": row["salt"], "nonce": nonce}

    def op_create(self, client, m):
        name = text(m.get("name"), 1, 14, "The caravan's name")
        crest = number(m.get("crest"), 3, "The crest")
        locked = bool(m.get("key"))
        salt = hexed(m.get("salt"), 16, "The password") if locked else ""
        key = hexed(m.get("key"), 32, "The password") if locked else ""
        if self.db.execute("SELECT COUNT(*) FROM caravans").fetchone()[0] >= self.max_caravans:
            raise Refused("This server has no room for more caravans.")
        if self.db.execute("SELECT 1 FROM caravans WHERE name=? COLLATE NOCASE", (name,)).fetchone():
            raise Refused("A caravan with that name already exists.")
        self.created = {h: t for h, t in self.created.items() if time.time() - t[-1] < 3600}
        times = [t for t in self.created.get(client.host, []) if time.time() - t < 3600]
        if len(times) >= NEW_PER_HOST and client.host not in HERE:
            raise Refused("Too many new caravans. Try again later.")
        self.created[client.host] = times + [time.time()]
        cid, now = secrets.token_hex(8), int(time.time())
        self.db.execute("INSERT INTO caravans(id,name,crest,salt,key,created,played) VALUES(?,?,?,?,?,?,?)",
                        (cid, name, crest, salt, key, now, now))
        log(f"{client.host} created caravan '{name}' ({cid})")
        return {"id": cid}

    def op_join(self, client, m):
        row = self.caravan(m.get("id"))
        cid = row["id"]
        who = m.get("member") if isinstance(m.get("member"), dict) else {}
        uid = hexed(who.get("uid"), 16, "The character")
        name = text(who.get("name"), 1, 7, "The character's name")
        look = [number(who.get(k), high, "The character") for k, high in
                (("tribe", 3), ("gender", 1), ("look", 3), ("trade", 7))]
        known = self.db.execute("SELECT token FROM members WHERE caravan=? AND uid=?", (cid, uid)).fetchone()
        token = m.get("token")
        trusted = known is not None and isinstance(token, str) and hmac.compare_digest(known["token"].encode(), token.encode())
        if not trusted:
            if row["key"]:
                self.check_guessing(client.host)
                nonce = client.nonces.pop(cid, None)
                proof = m.get("proof")
                good = nonce and hmac.new(bytes.fromhex(row["key"]), bytes.fromhex(nonce), hashlib.sha256).hexdigest()
                if not good or not isinstance(proof, str) or not hmac.compare_digest(good.encode(), proof.encode()):
                    if proof:
                        self.failures.setdefault(client.host, []).append(time.time())
                        raise Refused("That password is not right.")
                    return {"password": True, "joined": False}
            if known is not None:
                # Same character, lost token: the password (or an open caravan) is enough to come back.
                pass
            elif self.db.execute("SELECT COUNT(*) FROM members WHERE caravan=?", (cid,)).fetchone()[0] >= MAX_MEMBERS:
                raise Refused("This caravan is full.")
        if client.caravan is None and sum(1 for c in self.clients if c.caravan) >= self.max_players:
            raise Refused("This server is full.")
        for other in self.online(cid):
            if other.uid == uid and other is not client:   # a dropped connection that has not timed out yet
                other.send({"ev": "bye", "why": "This character joined from somewhere else."})
                self.leave(other)
                other.writer.close()
        self.leave(client)
        token, now = secrets.token_hex(16), int(time.time())
        self.db.execute("INSERT OR REPLACE INTO members VALUES(?,?,?,?,?,?,?,?,?)", (cid, uid, token, name, *look, now))
        client.caravan, client.uid, client.name = cid, uid, name
        log(f"{client.host} {name} joined '{row['name']}'")
        reply = {"joined": True, "token": token, "caravan": self.summary(row), "members": self.members(cid)}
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
        self.db.execute("UPDATE caravans SET played=? WHERE id=?", (int(time.time()), cid))
        row = self.caravan(cid)
        client.rev = None
        save = self.db.execute("SELECT data FROM saves WHERE caravan=? AND rev=?", (cid, row["rev"])).fetchone()
        self.announce(cid)
        return {"rev": row["rev"], "leads": out[0] is client,
                "data": base64.b64encode(save["data"]).decode() if save else ""}

    def op_save(self, client, m):
        cid = self.need_joined(client)
        row = self.caravan(cid)
        out = self.travelling.setdefault(cid, [])
        if client not in out:
            out.append(client)             # a save after a dropped connection
        if out[0] is not client:           # one world, one keeper: the others' characters are safe on their own PCs
            return {"rev": m.get("rev"), "kept": False, "leader": out[0].name}
        # Whoever takes over the lead has not stored anything yet, but was there when the last progress was stored.
        if type(m.get("rev")) is not int or row["rev"] not in (m["rev"], client.rev):
            raise Refused("The caravan moved on without you, so this progress was not stored.")
        try:
            data = base64.b64decode(m.get("data", ""), validate=True)
        except (binascii.Error, TypeError, ValueError):
            raise Refused("The save data is damaged.")
        if not 1 <= len(data) <= MAX_SAVE:
            raise Refused("The save data has the wrong size.")
        rev, now = row["rev"] + 1, int(time.time())
        year = max(1, min(number(m.get("year", 1), 9999, "The year"), 9999))
        self.db.execute("BEGIN IMMEDIATE")
        try:
            self.db.execute("INSERT INTO saves VALUES(?,?,?,?,?)", (cid, rev, data, client.name, now))
            self.db.execute("DELETE FROM saves WHERE caravan=? AND rev<=?", (cid, rev - BACKUPS))
            self.db.execute("UPDATE caravans SET rev=?, year=?, played=? WHERE id=?", (rev, year, now, cid))
            self.db.execute("COMMIT")
        except BaseException:
            self.db.execute("ROLLBACK")
            raise
        for c in out:
            c.rev = rev if c is not client else None
        log(f"{client.name} saved '{row['name']}' (revision {rev}, year {year})")
        self.announce(cid)
        return {"rev": rev, "kept": True}

    # ---- who is where; neither is answered
    def op_at(self, client, m):
        cid = client.caravan
        if cid is None or client not in self.travelling.get(cid, []):
            return None
        area, people = m.get("a"), m.get("p")
        if not isinstance(area, str) or len(area) > 32 or not isinstance(people, list) or len(people) > 4:
            return None
        if not area or area != client.area:
            moved = area.split("/")[0] != client.area.split("/")[0]
            client.area, client.since, client.saw = area, time.monotonic(), ""
            if moved:                      # friends in camp can follow
                self.announce(cid)
        client.size = max(1, len(people))
        entry = json.dumps({"id": client.id, "c": cid, "t": m.get("t"), "p": people}, separators=(",", ":"))
        client.at = entry if area and people and len(entry) <= MAX_AT else ""
        return None

    def op_tell(self, client, m):
        """Something that happened, for everybody of the same caravan in the same scene."""
        what = m.get("m")
        if client.caravan and client.area and isinstance(what, dict) and len(json.dumps(what)) <= MAX_TELL:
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
                if line != c.saw:
                    c.saw = line
                    c.send_text(line)

    async def run(self):
        while True:
            await asyncio.sleep(TICK)
            try:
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
                    message = json.loads(line)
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
                await writer.drain()
        except (asyncio.TimeoutError, ConnectionError, ValueError, asyncio.LimitOverrunError):
            pass
        except Exception as e:                # one bad request must not take the server down
            log(f"{client.host}: internal error {type(e).__name__}: {e}")
        finally:
            self.clients.discard(client)
            self.leave(client)
            writer.close()


def log(line):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), line, flush=True)


async def main(args):
    server = Server(args.db, args.name, args.players, args.caravans)
    listener = await asyncio.start_server(server.serve, args.host or None, args.port, limit=MAX_LINE)
    log(f"'{args.name}' is listening on port {args.port}, caravans in {args.db}")
    ticking = asyncio.create_task(server.run())
    async with listener:
        await listener.serve_forever()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Caravan server for the FFCC PC port")
    ap.add_argument("--name", default="Caravan Server", help="name shown in the game (default: Caravan Server)")
    ap.add_argument("--host", default="", help="address to listen on (default: all)")
    ap.add_argument("--port", type=int, default=27440)
    ap.add_argument("--db", default="caravans.db", help="where caravans are kept (default: caravans.db)")
    ap.add_argument("--players", type=int, default=128, help="most players at once")
    ap.add_argument("--caravans", type=int, default=200, help="most stored caravans")
    ap.add_argument("--list", action="store_true", help="show stored caravans and stop")
    ap.add_argument("--delete", metavar="ID", help="delete a caravan and stop")
    a = ap.parse_args()
    if a.list or a.delete:
        s = Server(a.db, a.name)
        if a.delete:
            print("deleted" if s.db.execute("DELETE FROM caravans WHERE id=?", (a.delete,)).rowcount else "no such caravan")
        for r in s.db.execute("SELECT * FROM caravans ORDER BY played DESC"):
            v = s.summary(r)
            print(f"{v['id']}  {v['name']:<14}  year {v['year']}  {v['members']} members  "
                  f"{'password' if v['locked'] else 'open'}  last played {time.strftime('%Y-%m-%d', time.localtime(v['played']))}")
        sys.exit()
    try:
        asyncio.run(main(a))
    except KeyboardInterrupt:
        pass
