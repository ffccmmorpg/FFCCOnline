"""python test_caravan_server.py - checks the caravan server over a real local connection."""
import asyncio, base64, hashlib, hmac, json, os, tempfile, unittest
import caravan_server as cs

cs.log = lambda line: None


class Peer:
    async def open(self, port):
        self.r, self.w = await asyncio.open_connection("127.0.0.1", port, limit=cs.MAX_LINE)
        self.events = []
        return self

    async def ask(self, op, **kw):
        self.w.write(json.dumps(dict(kw, op=op)).encode() + b"\n")
        while True:
            m = json.loads(await asyncio.wait_for(self.r.readline(), 5))
            if "ev" not in m:
                return m
            self.events.append(m)

    def tell(self, op, **kw):
        self.w.write(json.dumps(dict(kw, op=op)).encode() + b"\n")

    def close(self):
        self.w.close()


def who(n, name="Mira"):
    return {"uid": "%032x" % n, "name": name, "tribe": 3, "gender": 1, "look": 2, "trade": 0}


class CaravanServer(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.dir = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.db = os.path.join(self.dir.name, "c.db")
        self.s = cs.Server(self.db, "Test", max_players=3, max_caravans=3)
        self.l = await asyncio.start_server(self.s.serve, "127.0.0.1", 0, limit=cs.MAX_LINE)
        self.port = self.l.sockets[0].getsockname()[1]
        self.peers = []

    async def asyncTearDown(self):
        for p in self.peers:
            p.close()
        self.l.close()
        await asyncio.sleep(0.05)
        self.s.db.close()
        self.dir.cleanup()

    async def peer(self):
        self.peers.append(await Peer().open(self.port))
        return self.peers[-1]

    async def test_open_caravan_save_and_reload(self):
        a = await self.peer()
        self.assertEqual((await a.ask("status"))["players"], 0)
        cid = (await a.ask("create", name="Tipa", crest=1))["id"]
        self.assertFalse((await a.ask("create", name="tipa", crest=1))["ok"])
        self.assertTrue((await a.ask("join", id=cid, member=who(1)))["joined"])
        out = await a.ask("setout")
        self.assertEqual((out["rev"], out["data"]), (0, ""))
        blob = os.urandom(0x8BD0)
        self.assertEqual((await a.ask("save", rev=0, year=2, data=base64.b64encode(blob).decode()))["rev"], 1)
        self.assertFalse((await a.ask("save", rev=0, year=2, data="AAAA"))["ok"])
        a.close()
        await asyncio.sleep(0.05)
        b = await self.peer()
        row = (await b.ask("list"))["caravans"][0]
        self.assertEqual((row["name"], row["year"], row["online"], row["members"], row["out"]), ("Tipa", 2, 0, 1, ""))
        await b.ask("join", id=cid, member=who(2, "Rolf"))
        self.assertEqual(base64.b64decode((await b.ask("setout"))["data"]), blob)

    async def together(self):
        a, b = await self.peer(), await self.peer()
        cid = (await a.ask("create", name="Tipa", crest=1))["id"]
        await a.ask("join", id=cid, member=who(1))
        await b.ask("join", id=cid, member=who(2, "Rolf"))
        return cid, a, b

    async def test_travelling_together(self):
        cid, a, b = await self.together()
        self.assertTrue((await a.ask("setout"))["leads"])
        self.assertFalse((await b.ask("setout"))["leads"])
        self.assertEqual([m["out"] for m in b.events[-1]["members"]], [True, True])
        self.assertFalse((await b.ask("save", rev=0, data="AAAA"))["kept"])      # the leader keeps the world
        self.assertEqual((await a.ask("save", rev=0, data="AAAA"))["rev"], 1)
        a.close()
        await asyncio.sleep(0.1)
        self.assertEqual((await b.ask("save", rev=0, data="BBBB"))["rev"], 2)     # leads now, and was there all along
        self.assertFalse((await b.ask("save", rev=0, data="BBBB"))["ok"])
        self.assertEqual((await b.ask("setout"))["rev"], 2)
        self.assertEqual((await b.ask("save", rev=2, data="BBBB"))["rev"], 3)

    async def test_people_in_the_same_scene_see_each_other(self):
        cid, a, b = await self.together()
        c = await self.peer()
        other = (await c.ask("create", name="Alfitaria", crest=0))["id"]
        await c.ask("join", id=other, member=who(3, "Knut"))
        for p in (a, b, c):
            await p.ask("setout")
        a.tell("at", a="village_0/1", t=5, p=[[0, 1.5, "idle"]])
        await a.ask("ping")
        b.tell("at", a="village_0/1", t=6, p=[[0, 2]])
        c.tell("at", a="village_0/1", t=7, p=[[0, 3]])
        await b.ask("ping"); await c.ask("ping")
        self.s.tick()
        await c.ask("ping"); await b.ask("ping")
        seen = [m for m in c.events if m["ev"] == "seen"][-1]
        self.assertEqual(sorted(p["c"] for p in seen["p"]), sorted([cid, cid]))
        self.assertEqual(seen["host"], seen["me"])                                 # own caravan, own monsters
        seen = [m for m in b.events if m["ev"] == "seen"][-1]
        self.assertNotEqual(seen["host"], seen["me"])                              # Mira was there first
        self.assertIn([0, 1.5, "idle"], [p["p"][0] for p in seen["p"]])
        a.tell("tell", m={"hit": 3})
        await a.ask("ping"); await b.ask("ping"); await c.ask("ping")
        self.assertEqual([m["m"] for m in b.events if m["ev"] == "told"], [{"hit": 3}])
        self.assertFalse([m for m in c.events if m["ev"] == "told"])
        for bad in (dict(a=5, p=[]), dict(a="x", p="y"), dict(a="x" * 99, p=[]), dict(a="x", p=[["z" * 5000]]), {}):
            c.tell("at", **bad)
        self.assertTrue((await c.ask("ping"))["ok"])
        self.s.tick()

    async def crowd(self, caravan, sizes, area="village_0/1"):
        out = []
        for n, size in enumerate(sizes):
            c = cs.Client(type("W", (), {"get_extra_info": lambda s, k: None, "is_closing": lambda s: True})())
            c.caravan, c.name, c.area, c.size, c.at = caravan, "x", area, size, "{}"
            self.s.clients.add(c)
            out.append(c)
        return out

    async def test_crowds_are_split(self):
        def groups():
            here = {}
            for c in self.s.clients:
                here.setdefault(c.caravan, []).append(c)
            got = {}
            for cid, g in self.s.split("village_0/1", here).items():
                got.setdefault(g, []).append(cid)
            return {g: sum(c.size for cid in cids for c in here[cid]) for g, cids in got.items()}, got
        for i in range(40):
            await self.crowd("c%02d" % i, [1] * (1 + i % 4))
        load, got = groups()
        self.assertEqual(sum(load.values()), 100)
        self.assertLessEqual(max(load.values()), 16)
        self.assertLessEqual(len(load), 8)
        self.assertEqual(groups()[1], got)                              # nobody jumps about without a reason
        await self.crowd("c00", [1] * 9)                                # a caravan grows, and stays together
        load, got = groups()
        self.assertLessEqual(max(load.values()), 16)
        for c in list(self.s.clients)[:]:                               # nearly all leave: the rest meet again
            if c.caravan not in ("c01", "c22", "c38"):
                self.s.clients.discard(c)
        for _ in range(4):
            load, got = groups()
        self.assertEqual(len(load), 1)
        self.s.tick()
        self.s.clients.clear()

    async def test_coming_back_after_a_dropped_line(self):
        cid, a, b = await self.together()
        for p in (a, b):
            await p.ask("setout")
            p.tell("at", a="river_0/23", t=1, p=[[0]])
            await p.ask("ping")
        self.s.tick()
        await b.ask("ping")
        seen = [e for e in b.events if e["ev"] == "seen"][-1]
        self.assertNotEqual(seen["host"], seen["me"])           # a was here first and runs the monsters
        again = await self.peer()                               # a's line died, but the server has not noticed
        self.assertTrue((await again.ask("join", id=cid, member=who(1)))["joined"])
        await again.ask("setout")
        again.tell("at", a="river_0/23", t=2, p=[[0]])
        await again.ask("ping")
        self.s.tick()
        await b.ask("ping")
        seen = [e for e in b.events if e["ev"] == "seen"][-1]
        self.assertEqual((seen["host"], len(seen["p"])), (seen["me"], 1))      # b took over; a is there once, not twice
        again.tell("tell", m={"a": "river_0/23", "t": ["x"]})
        await again.ask("ping")
        await b.ask("ping")
        self.assertEqual([e["m"]["t"] for e in b.events if e["ev"] == "told"], [["x"]])

    async def host(self, p):
        self.s.tick()
        await p.ask("ping")
        seen = [e for e in p.events if e["ev"] == "seen"][-1]
        return seen["hn"], seen["n"]

    async def test_the_leader_hosts_unless_a_friend_was_there_long_before(self):
        cid, a, b = await self.together()                       # Mira leads, Rolf follows
        await a.ask("setout"); await b.ask("setout")
        async def go(p, area):
            p.tell("at", a=area, t=1, p=[] if area.startswith("world") else [[0]])
            await p.ask("ping")
        await go(b, "river_0/23"); await go(a, "river_0/23")
        self.assertEqual(await self.host(b), ("Mira", 2))       # she only loaded a little longer
        await go(b, "river_1/5")
        self.assertEqual(await self.host(b), ("Rolf", 1))
        next(c for c in self.s.clients if c.name == "Rolf").since -= 60
        await go(a, "river_1/5")
        self.assertEqual(await self.host(a), ("Rolf", 2))       # he knows what has happened here
        await go(b, "world/0"); await go(a, "world/0")
        next(c for c in self.s.clients if c.name == "Rolf").since -= 60
        self.assertEqual(await self.host(b), ("Mira", 2))       # but the map is the leader's
        await a.ask("leave")
        self.assertEqual(await self.host(b), ("Rolf", 1))

    async def test_a_new_leader_can_store_progress(self):
        cid, a, b = await self.together()
        await a.ask("setout"); await b.ask("setout")
        data = base64.b64encode(b"x" * 100).decode()
        self.assertTrue((await a.ask("save", rev=0, year=1, data=data))["kept"])
        self.assertFalse((await b.ask("save", rev=0, year=1, data=data))["kept"])
        await a.ask("leave")
        r = await b.ask("save", rev=0, year=2, data=data)       # b still knows revision 0, but saw it all
        self.assertTrue(r["kept"])
        self.assertEqual(r["rev"], 2)
        await b.ask("leave")
        c = await self.peer()
        await c.ask("join", id=cid, member=who(1))
        self.assertFalse((await c.ask("save", rev=1, year=1, data=data))["ok"])       # was away meanwhile

    async def test_friends_in_camp_hear_where_the_travellers_are(self):
        cid, a, b = await self.together()
        await a.ask("setout")
        where = lambda: [e["caravan"]["where"] for e in b.events if e["ev"] == "members"][-1]
        for area, scene in (("river_0/23", "river_0"), ("river_1/5", "river_1"), ("", "")):
            a.tell("at", a=area, t=1, p=[[0]] if area else [])
            await a.ask("ping"); await b.ask("ping")
            self.assertEqual(where(), scene)

    async def test_a_silent_line_is_given_up(self):
        before, cs.IDLE_SECONDS = cs.IDLE_SECONDS, 0.3
        try:
            cid, a, b = await self.together()
            for _ in range(5):
                await asyncio.sleep(0.12)
                await b.ask("ping")
            self.assertEqual([m["name"] for m in b.events[-1]["members"] if m["online"]], ["Rolf"])
        finally:
            cs.IDLE_SECONDS = before

    async def test_password_and_token(self):
        a = await self.peer()
        salt = "ab" * 16
        key = hashlib.pbkdf2_hmac("sha256", b"moogle", bytes.fromhex(salt), 1000)
        cid = (await a.ask("create", name="Secret", crest=0, salt=salt, key=key.hex()))["id"]
        listed = (await a.ask("list"))["caravans"][0]
        self.assertTrue(listed["locked"])
        self.assertNotIn("key", listed)
        self.assertTrue((await a.ask("join", id=cid, member=who(1)))["password"])
        c = await a.ask("challenge", id=cid)
        proof = hmac.new(key, bytes.fromhex(c["nonce"]), hashlib.sha256).hexdigest()
        joined = await a.ask("join", id=cid, member=who(1), proof=proof)
        self.assertTrue(joined["joined"])
        b = await self.peer()
        self.assertFalse((await b.ask("join", id=cid, member=who(2), proof=proof))["ok"])   # a replayed answer
        self.assertTrue((await b.ask("join", id=cid, member=who(2), token=joined["token"]))["password"])
        self.assertTrue((await b.ask("join", id=cid, member=who(1), token=joined["token"]))["joined"])
        for _ in range(12):
            await b.ask("challenge", id=cid)
            last = await b.ask("join", id=cid, member=who(3), proof="00" * 32)
        self.assertIn("Too many", last["error"])

    async def test_limits_and_bad_input(self):
        a = await self.peer()
        for bad in (dict(name="", crest=0), dict(name="x" * 15, crest=0), dict(name="a", crest=9), dict(name=5, crest=0),
                    dict(name="a", crest=0, key="zz", salt="ab" * 16), dict(name="\u3042", crest=0), dict(name="a", crest=True)):
            self.assertFalse((await a.ask("create", **bad))["ok"], bad)
        ids = [(await a.ask("create", name="c%d" % i, crest=0))["id"] for i in range(3)]
        self.assertIn("room", (await a.ask("create", name="c9", crest=0))["error"])
        for bad in (None, {}, dict(who(1), name="toolongname"), dict(who(1), uid="1"), dict(who(1), tribe=-1)):
            self.assertFalse((await a.ask("join", id=ids[0], member=bad))["ok"], bad)
        self.assertFalse((await a.ask("join", id=["x"], member=who(1)))["ok"])
        self.assertFalse((await a.ask("setout"))["ok"])
        await a.ask("join", id=ids[0], member=who(1))
        for data in ("", "!!", base64.b64encode(b"x" * (cs.MAX_SAVE + 1)).decode()):
            self.assertFalse((await a.ask("save", rev=0, data=data))["ok"])
        for i in (2, 3):
            await (await self.peer()).ask("join", id=ids[0], member=who(i))
        self.assertIn("full", (await (await self.peer()).ask("join", id=ids[0], member=who(4)))["error"])
        for junk in (b"GET / HTTP/1.1\r\n", b"[]\n", b'{"op":"__init__"}\n', b"[" * 100000 + b"\n", b"x" * (cs.MAX_LINE + 9)):
            p = await self.peer()
            p.w.write(junk)
            self.assertEqual(await asyncio.wait_for(p.r.read(), 5), b"")
        self.assertTrue((await a.ask("status"))["ok"])

    async def test_backups_are_limited(self):
        a = await self.peer()
        cid = (await a.ask("create", name="Tipa", crest=1))["id"]
        await a.ask("join", id=cid, member=who(1))
        for i in range(14):
            self.assertEqual((await a.ask("save", rev=i, data="AAAA"))["rev"], i + 1)
        self.assertEqual(self.s.db.execute("SELECT COUNT(*) FROM saves").fetchone()[0], cs.BACKUPS)


if __name__ == "__main__":
    unittest.main()
