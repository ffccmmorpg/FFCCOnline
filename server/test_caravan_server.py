"""python test_caravan_server.py - checks the caravan server over a real local connection."""
import asyncio, base64, hashlib, hmac, json, os, unittest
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


def caravan(n, name="Tipa", **kw):
    return dict({"id": "%032x" % n, "name": name, "crest": 1, "salt": "", "key": "", "members": [], "stamp": "", "history": [],
                 "data": "", "year": 1, "played": 5}, **kw)


def saved(before, stamp, data="AAAA", year=1):
    """The copy after one more save."""
    return dict(before, stamp="%016x" % stamp, history=before["history"] + [before["stamp"]], data=data, year=year, played=stamp)


class CaravanServer(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.s = cs.Server("Test", max_players=3, max_caravans=3)
        self.l = await asyncio.start_server(self.s.serve, "127.0.0.1", 0, limit=cs.MAX_LINE)
        self.port = self.l.sockets[0].getsockname()[1]
        self.peers = []

    async def asyncTearDown(self):
        for p in self.peers:
            p.close()
        self.l.close()
        await asyncio.sleep(0.05)

    async def peer(self):
        self.peers.append(await Peer().open(self.port))
        return self.peers[-1]

    async def open(self, p, copy):
        return (await p.ask("open", copy=copy))["id"]

    async def test_the_list_shows_only_caravans_in_use(self):
        a, b = await self.peer(), await self.peer()
        self.assertEqual((await a.ask("status"))["players"], 0)
        blob = base64.b64encode(os.urandom(0x8BD0)).decode()
        mine = saved(caravan(1), 7, blob, 2)
        cid = await self.open(a, mine)
        self.assertNotIn(mine["id"], cid)
        self.assertEqual((await b.ask("list"))["caravans"], [])
        self.assertTrue((await a.ask("join", id=cid, member=who(1)))["joined"])
        listed = await b.ask("list")
        self.assertNotIn(mine["id"], json.dumps(listed))
        row = listed["caravans"][0]
        self.assertEqual((row["name"], row["year"], row["online"], row["members"], row["out"]), ("Tipa", 2, 1, 1, ""))
        got = (await b.ask("join", id=cid, member=who(2, "Rolf")))["copy"]                 # everybody gets a copy
        self.assertEqual((got["id"], got["data"], [m["name"] for m in got["members"]]), (mine["id"], blob, ["Mira", "Rolf"]))
        self.assertEqual((await b.ask("setout"))["copy"]["data"], blob)
        a.close(); b.close()
        await asyncio.sleep(0.05)
        c = await self.peer()
        self.assertEqual((await c.ask("list"))["caravans"], [])
        self.assertEqual(len(self.s.caravans), 1)                                           # held for a while
        before, cs.HOLD, cs.TICK = (cs.HOLD, cs.TICK), -1, 0.01
        run = asyncio.create_task(self.s.run())
        await asyncio.sleep(0.05)
        run.cancel(); cs.HOLD, cs.TICK = before
        self.assertEqual((self.s.caravans, self.s.empty), ({}, {}))
        self.assertIn("Nobody", (await c.ask("join", id=cid, member=who(1)))["error"])

    async def test_members_bring_their_copies(self):
        a, b = await self.peer(), await self.peer()
        first = saved(caravan(1), 1)
        mine, theirs = saved(first, 2, "BBBB"), saved(first, 3, "CCCC")
        cid = await self.open(a, mine)
        self.assertEqual(await self.open(b, theirs), cid)                                   # is open already: nothing changes
        await a.ask("join", id=cid, member=who(1))
        self.assertEqual((await b.ask("join", id=cid, member=who(2, "Rolf")))["copy"]["data"], "BBBB")
        self.assertTrue((await b.ask("replace", copy=theirs))["ok"])                       # nobody is out: may be exchanged
        await a.ask("ping")
        self.assertEqual([m["copy"]["data"] for m in a.events if m["ev"] == "progress"], ["CCCC"])
        await a.ask("setout")
        self.assertIn("Mira", (await b.ask("replace", copy=mine))["error"])
        self.assertFalse((await a.ask("replace", copy=caravan(2)))["ok"])                   # another caravan's
        self.assertIn("moved on", (await a.ask("save", **saved(mine, 9)))["error"])         # does not follow from "theirs"
        self.assertTrue((await a.ask("save", **saved(saved(theirs, 10), 11)))["kept"])      # two saves later: fine

    async def travel(self, p, n, name, copy):
        cid = await self.open(p, copy)
        self.assertTrue((await p.ask("join", id=cid, member=who(n, name)))["joined"])
        self.assertTrue((await p.ask("setout"))["ok"])

    async def together(self):
        a, b = await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1))
        await a.ask("join", id=cid, member=who(1))
        await b.ask("join", id=cid, member=who(2, "Rolf"))
        return cid, a, b

    async def test_everybody_knows_how_many_fight_and_who_filled_a_level(self):
        a, b = await self.peer(), await self.peer()
        await self.travel(a, 1, "Mira", caravan(1))
        await b.ask("join", id=(await b.ask("open", copy=caravan(1)))["id"], member=who(2, "Rolf"))
        a.tell("at", a="river_0/23", t=1, p=[{}, {}], n=2, s=2)
        await a.ask("status"); await b.ask("status")
        m = [e for e in b.events if e["ev"] == "members"][-1]
        self.assertEqual(m["levels"], [["river_0", 2]])
        self.assertEqual({x["name"]: x["n"] for x in m["members"]}, {"Mira": 2, "Rolf": 1})

    async def test_the_camp_shows_how_many_play_on_each_pc(self):
        cid, a, b = await self.together()
        b.tell("at", a="", t=0, p=[], n=3, s=0)
        await b.ask("status"); await a.ask("status")
        m = [e for e in a.events if e["ev"] == "members"][-1]
        self.assertEqual({x["name"]: (x["n"], x["out"]) for x in m["members"]}, {"Mira": (1, False), "Rolf": (3, False)})

    async def test_everybody_in_camp_is_known_by_name(self):
        cid, a, b = await self.together()
        lys = {"name": "Lys", "tribe": 2, "gender": 1, "look": 3}
        b.tell("at", a="", t=0, p=[], n=2, s=0, w=[lys])
        await b.ask("status"); await a.ask("status")
        rows = lambda: {x["name"]: x["mates"] for x in [e for e in a.events if e["ev"] == "members"][-1]["members"]}
        self.assertEqual(rows(), {"Mira": [], "Rolf": [lys]})
        for bad in ("x", [1], [dict(lys, name="")], [dict(lys, tribe=9)], [lys] * 4):
            b.tell("at", a="", t=0, p=[], n=2, s=0, w=bad)
        b.tell("at", a="", t=0, p=[], n=2, s=0)             # says nothing of them: as before
        await b.ask("status"); await a.ask("status")
        self.assertEqual(rows()["Rolf"], [lys])
        b.tell("at", a="", t=0, p=[], n=1, s=0, w=[])
        await b.ask("status"); await a.ask("status")
        self.assertEqual(rows()["Rolf"], [])

    async def test_the_camp_knows_who_is_getting_ready(self):
        cid, a, b = await self.together()
        for told, seen in ((2, 2), (0, 0), (3, 3), ("x", 0), (9, 0)):
            b.tell("at", a="", t=0, p=[], n=1, s=0, w=[], b=told)
            await b.ask("status"); await a.ask("status")
            m = [e for e in a.events if e["ev"] == "members"][-1]
            self.assertEqual({x["name"]: x["b"] for x in m["members"]}, {"Mira": 0, "Rolf": seen})

    async def test_the_rule_for_prizes_travels_with_the_caravan(self):
        a, b = await self.peer(), await self.peer()
        for n, copy, rule in ((1, caravan(1), 0), (2, caravan(2, prizes=1), 1)):
            cid = await self.open(a, copy)
            joined = await b.ask("join", id=cid, member=who(n))
            self.assertEqual((joined["copy"]["prizes"], joined["caravan"]["prizes"]), (rule, rule))
        self.assertFalse((await a.ask("open", copy=caravan(3, prizes=7)))["ok"])

    async def test_travelling_together(self):
        cid, a, b = await self.together()
        self.assertTrue((await a.ask("setout"))["leads"])
        self.assertFalse((await b.ask("setout"))["leads"])
        self.assertEqual([m["out"] for m in b.events[-1]["members"]], [True, True])
        one = saved(caravan(1), 1)
        self.assertFalse((await b.ask("save", **one))["kept"])                    # the leader keeps the world
        self.assertTrue((await a.ask("save", **one))["kept"])
        a.close()
        await asyncio.sleep(0.1)
        await b.ask("ping")
        got = [m["copy"] for m in b.events if m["ev"] == "progress"][-1]
        self.assertEqual(got["stamp"], one["stamp"])
        self.assertTrue((await b.ask("save", **saved(got, 2)))["kept"])           # leads now, and continues from there
        self.assertFalse((await b.ask("save", **saved(one, 3)))["ok"])
        self.assertEqual((await b.ask("setout"))["copy"]["stamp"], "%016x" % 2)

    async def test_people_in_the_same_scene_see_each_other(self):
        cid, a, b = await self.together()
        c = await self.peer()
        other = await self.open(c, caravan(2, "Alfitaria"))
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

    async def test_password(self):
        a = await self.peer()
        salt = "ab" * 16
        key = hashlib.pbkdf2_hmac("sha256", b"moogle", bytes.fromhex(salt), 1000)
        cid = await self.open(a, caravan(1, "Secret", salt=salt, key=key.hex()))
        self.assertTrue((await a.ask("join", id=cid, member=who(1)))["password"])
        proof = lambda c: hmac.new(key, bytes.fromhex(c["nonce"]), hashlib.sha256).hexdigest()
        used = proof(await a.ask("challenge", id=cid))
        self.assertTrue((await a.ask("join", id=cid, member=who(1), proof=used))["joined"])
        listed = (await a.ask("list"))["caravans"][0]
        self.assertTrue(listed["locked"])
        self.assertNotIn(key.hex(), json.dumps(listed))
        b = await self.peer()
        self.assertFalse((await b.ask("join", id=cid, member=who(2), proof=used))["ok"])        # a replayed answer
        self.assertNotIn("copy", await b.ask("join", id=cid, member=who(2)))
        for _ in range(12):
            await b.ask("challenge", id=cid)
            last = await b.ask("join", id=cid, member=who(3), proof="00" * 32)
        self.assertIn("Too many", last["error"])

    async def test_limits_and_bad_input(self):
        a = await self.peer()
        good = saved(caravan(1), 1)
        for bad in (dict(name=""), dict(name="x" * 15), dict(crest=9), dict(name=5), dict(crest=True), dict(name="\u3042"),
                    dict(key="zz", salt="ab" * 16), dict(id="1"), dict(id=5), dict(members=None), dict(members=[5]), dict(members=[who(1)]),
                    dict(members=[dict(who(1), seen=1)] * 65), dict(stamp="x"), dict(history=5), dict(history=["x"]), dict(history=["1" * 16] * 1001),
                    dict(data=""), dict(data="!!"), dict(data=5), dict(data=base64.b64encode(b"x" * (cs.MAX_SAVE + 1)).decode()),
                    dict(year="x"), dict(year=10000), dict(played=-1)):
            self.assertFalse((await a.ask("open", copy=dict(good, **bad)))["ok"], bad)
        self.assertFalse((await a.ask("open", copy=[]))["ok"])
        self.assertFalse((await a.ask("open"))["ok"])
        full = dict(good, members=[dict(who(i), seen=1) for i in range(64)], history=["1" * 16] * 1000, data=base64.b64encode(b"x" * cs.MAX_SAVE).decode())
        ids = [await self.open(a, dict(full, id="%032x" % i)) for i in range(3)]
        self.assertIn("room", (await a.ask("open", copy=caravan(9)))["error"])
        self.assertIn("full", (await a.ask("join", id=ids[0], member=who(99)))["error"])
        for bad in (None, {}, dict(who(1), name="toolongname"), dict(who(1), uid="1"), dict(who(1), tribe=-1)):
            self.assertFalse((await a.ask("join", id=ids[0], member=bad))["ok"], bad)
        self.assertFalse((await a.ask("join", id=["x"], member=who(1)))["ok"])
        self.assertFalse((await a.ask("setout"))["ok"])
        self.assertFalse((await a.ask("save", **good))["ok"])
        for i in (1, 2, 3):
            self.assertTrue((await (a if i == 1 else await self.peer()).ask("join", id=ids[0], member=who(i)))["ok"])
        self.assertFalse((await a.ask("save"))["ok"])
        self.assertIn("full", (await (await self.peer()).ask("join", id=ids[0], member=who(4)))["error"])
        for junk in (b"GET / HTTP/1.1\r\n", b"[]\n", b'{"op":"__init__"}\n', b"[" * 100000 + b"\n", b"x" * (cs.MAX_LINE + 9)):
            p = await self.peer()
            p.w.write(junk)
            self.assertEqual(await asyncio.wait_for(p.r.read(), 5), b"")
        self.assertTrue((await a.ask("status"))["ok"])


    async def test_nobody_passes_on_what_the_others_cannot_read(self):
        run = asyncio.create_task(self.s.run())
        self.addCleanup(run.cancel)
        b = await self.peer()
        await self.travel(b, 2, "Tom", caravan(8))
        b.tell("at", a="river_0/1", t=1, p=[[1, 2, 3]])
        for bad in ('{"op":"at","a":"river_0/1","t":1,"p":[[1e999]]}', '{"op":"at","a":"river_0/1","t":NaN,"p":[[1]]}',
                    '{"op":"at","a":"river_0/1","t":1,"p":' + "[" * 40 + "]" * 40 + "}", '{"op":"at","a":"river_0/1","t":1,"p":[[1' + "0" * 400 + "]]}"):
            c = await self.peer()
            await self.travel(c, 3, "Rolf", caravan(9))
            c.w.write(bad.encode() + b"\n")
            await asyncio.sleep(0.25)
            c.close()
            await asyncio.sleep(0.05)
        await b.ask("ping")
        for m in b.events:
            text = json.dumps(m)
            self.assertNotIn("Infinity", text); self.assertNotIn("NaN", text); self.assertNotIn("[[[[[[[[", text); self.assertNotIn("0" * 50, text)
        self.assertTrue((await b.ask("ping"))["ok"])
        c = await self.peer()                          # and what is fine still arrives
        await self.travel(c, 3, "Rolf", caravan(9))
        c.tell("at", a="river_0/1", t=5, p=[[1, "run", 3]])
        await asyncio.sleep(0.3); await b.ask("ping")
        self.assertIn([1, "run", 3], [q for m in b.events if m["ev"] == "seen" for o in m["p"] for q in o["p"]])

    async def test_whoever_stops_reading_is_cut_off(self):
        idle, bye = cs.IDLE_SECONDS, cs.GOODBYE
        cs.IDLE_SECONDS, cs.GOODBYE = 0.6, 0.3
        try:
            a = await self.peer()
            await self.travel(a, 1, "Mira", caravan(7, name="Tipa"))
            client = next(iter(self.s.clients))
            a.w.transport.pause_reading()
            for _ in range(400):
                if client.writer.is_closing(): break
                client.writer.write(b"x" * 20000)
            a.w.write(b'{"op":"ping"}\n')
            await asyncio.sleep(1.6)
            self.assertNotIn(client, self.s.clients)
            self.assertEqual(client.writer.transport.get_write_buffer_size(), 0)
        finally:
            cs.IDLE_SECONDS, cs.GOODBYE = idle, bye

    async def test_a_caravan_cannot_grow_past_the_limit_on_the_way(self):
        crowd = cs.CROWD
        cs.CROWD = 4
        try:
            a, b = await self.peer(), await self.peer()
            await self.travel(a, 1, "Mira", caravan(7)); await self.travel(b, 2, "Tom", caravan(7))
            for p in (a, b):
                p.tell("at", a="river_0/1", t=1, p=[[1], [2], [3], [4]])
            await a.ask("ping"); await b.ask("ping")
            self.assertLessEqual(sum(c.size for c in self.s.clients), 5)
        finally:
            cs.CROWD = crowd

    def test_limits_count_a_whole_ipv6_network(self):
        self.assertEqual(cs.network("2001:db8:1:2::5"), cs.network("2001:db8:1:2:ffff::1"))
        self.assertNotEqual(cs.network("2001:db8:1:2::5"), cs.network("2001:db8:1:3::5"))
        self.assertEqual(cs.network("::ffff:10.0.0.1"), "10.0.0.1")
        self.assertIn(cs.network("::1"), cs.HERE)


if __name__ == "__main__":
    unittest.main()
