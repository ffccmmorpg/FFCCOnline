"""python test_caravan_server.py - checks the caravan server over a real local connection."""
import asyncio, base64, hashlib, hmac, json, os, re, tempfile, time, unittest
import admin_web, public_web
import caravan_server as cs

cs.log = lambda line: None


class Peer:
    async def open(self, port, greet=True):
        self.r, self.w = await asyncio.open_connection("127.0.0.1", port, limit=cs.MAX_LINE)
        self.events = []
        if greet:
            await self.ask("status", v=cs.VERSION)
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


class Meeting(unittest.IsolatedAsyncioTestCase):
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

    async def peer(self, greet=True):
        self.peers.append(await Peer().open(self.port, greet))
        return self.peers[-1]

    async def open(self, p, copy):
        return (await p.ask("open", copy=copy))["id"]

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


class CaravanServer(Meeting):
    async def test_options_from_another_server_count(self):
        a = await self.peer()
        cid = await self.open(a, caravan(1, moogle=1, circle=100))
        await a.ask("join", id=cid, member=who(1)); await a.ask("leave")
        await self.open(a, caravan(1, moogle=0, circle=150))                                # changed elsewhere while it was still open here
        got = (await a.ask("join", id=cid, member=who(1)))["caravan"]
        self.assertEqual((got["moogle"], got["circle"]), (0, 150)); await a.ask("leave")
        await self.open(a, caravan(1))                                                      # an older game knows of no options
        got = (await a.ask("join", id=cid, member=who(1)))["caravan"]
        self.assertEqual((got["moogle"], got["circle"]), (0, 150))

    async def test_two_who_look_the_same(self):
        a, b = await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1))
        first = await a.ask("join", id=cid, member=who(1))
        second = await b.ask("join", id=cid, member=who(2))
        self.assertNotEqual(first["me"], second["me"])
        self.assertEqual({m["id"]: m["head"] for m in second["members"]}, {first["me"]: True, second["me"]: False})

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
        await a.ask("setout")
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

    async def test_only_games_of_the_same_version_may_connect(self):
        a = await self.peer()
        cid = await self.open(a, caravan(1))
        await a.ask("join", id=cid, member=who(1))
        old = [dict(op="open", copy=caravan(2)), dict(op="hold", id=cid), dict(op="join", id=cid, member=who(2, "Rolf")), dict(op="list"), dict(op="ping"), dict(op="challenge", id=cid)]
        for v, word in ((None, "Outdated client"), ("0.2.2", "Outdated client"), ("x", "Outdated client"), (5, "Outdated client"), ("99.0.0", "Outdated server")):
            more = {} if v is None else {"v": v}
            for m in old:
                p = await self.peer(greet=False)
                got = await p.ask(**m, **more)
                self.assertEqual((got["ok"], got["error"][:15], len(got)), (False, word, 2), m)
                self.assertEqual(await asyncio.wait_for(p.r.read(), 5), b"")                # disconnected
            p = await self.peer(greet=False)
            got = await p.ask("status", n=3, **more)                                         # hears the version, and nothing about who plays
            self.assertEqual((got["version"], got["refused"][:15], got["n"], "players" in got), (cs.VERSION, word, 3, False))
            p.tell("list")
            self.assertEqual(await asyncio.wait_for(p.r.read(), 5), b"")
        p = await self.peer(greet=False)
        self.assertFalse((await p.ask("list", v=cs.VERSION))["ok"])                          # "status" comes first
        await asyncio.sleep(0.05)
        b = await self.peer()
        self.assertEqual(((await b.ask("list"))["caravans"][0]["players"], len(self.s.caravans), len(self.s.clients)), (1, 1, 2))
        self.assertTrue(cs.newer("0.10.0", "0.9.9"))
        self.assertTrue((await b.ask("join", id=cid, member=who(2, "Rolf")))["joined"])

    def test_the_game_is_made_for_this_server(self):
        path = os.path.join(os.path.dirname(os.path.abspath(cs.__file__)), "..", "runtime", "src", "hle", "ffcc", "online", "online_client.h")
        with open(path, encoding="utf-8") as f:
            self.assertEqual(re.search(r'kServerVersion = "([^"]+)"', f.read()).group(1), cs.VERSION)

    async def test_members_bring_their_copies(self):
        a, b = await self.peer(), await self.peer()
        first = saved(caravan(1), 1)
        mine, theirs = saved(first, 2, "BBBB"), saved(first, 3, "CCCC")
        cid = await self.open(a, mine)
        self.assertEqual(await self.open(b, theirs), cid)                                   # is open already: nothing changes
        await a.ask("join", id=cid, member=who(1))
        self.assertEqual((await b.ask("join", id=cid, member=who(2, "Rolf")))["copy"]["data"], "BBBB")
        self.assertIn("host's progress", (await b.ask("replace", copy=theirs))["error"])
        await a.ask("ping")
        self.assertEqual([m for m in a.events if m["ev"] == "progress"], [])
        self.assertEqual((await a.ask("setout"))["copy"]["data"], "BBBB")
        self.assertIn("moved on", (await a.ask("save", **saved(theirs, 9)))["error"])       # does not follow from "mine"
        self.assertTrue((await a.ask("save", **saved(saved(mine, 10), 11)))["kept"])        # two saves later: fine

    async def test_only_the_host_brings_progress(self):
        a, b, c = [await self.peer() for _ in range(3)]
        first = saved(caravan(1), 1)
        mine, theirs = saved(first, 2, "BBBB"), saved(saved(first, 2, "BBBB"), 3, "CCCC")   # even one that claims to go on from it
        cid = await self.open(a, mine)
        await a.ask("join", id=cid, member=who(1))
        await self.open(b, theirs)
        got = await b.ask("join", id=cid, member=who(2, "Rolf"))
        self.assertEqual((got["copy"]["data"], got["caravan"]["head"]), ("BBBB", "Mira"))
        self.assertEqual({m["name"]: m["head"] for m in got["members"]}, {"Mira": True, "Rolf": False})
        self.assertIn("Mira is the host", (await b.ask("setout"))["error"])                 # nor by setting out first
        self.assertFalse((await b.ask("save", **theirs))["kept"])                           # nor by saving
        self.assertEqual(self.s.caravans[cid]["data"], "BBBB")
        self.assertIn("Mira is the host", (await b.ask("setout"))["error"])
        self.assertTrue((await a.ask("setout"))["leads"])
        self.assertFalse((await b.ask("setout"))["leads"])
        await a.ask("leave"); await b.ask("leave")
        await self.open(c, theirs)                                                          # whoever comes first next time
        got = await c.ask("join", id=cid, member=who(3, "Knut"))
        self.assertEqual((got["copy"]["data"], got["caravan"]["head"], len(got["members"])), ("CCCC", "Knut", 3))

    async def test_the_next_one_hosts_with_the_progress_as_it_is(self):
        cid, a, b = await self.together()
        await self.open(b, saved(caravan(1), 8, "EVIL"))
        await a.ask("setout")
        one = saved(caravan(1), 1, "BBBB")
        await a.ask("save", **one)
        await a.ask("leave")
        self.assertEqual((await b.ask("setout"))["copy"]["data"], "BBBB")
        self.assertTrue((await b.ask("save", **saved(one, 2, "DDDD")))["kept"])
        await a.ask("join", id=cid, member=who(1))                                          # back, as a guest now
        self.assertFalse((await a.ask("setout"))["leads"])
        self.assertFalse((await a.ask("save", **saved(one, 3)))["kept"])
        self.assertEqual(self.s.caravans[cid]["data"], "DDDD")

    async def test_a_host_who_lost_the_connection_is_host_again(self):
        cid, a, b = await self.together()
        await a.ask("setout")
        a.close()
        await asyncio.sleep(0.1)
        again = await self.peer()
        self.assertEqual((await b.ask("list"))["caravans"][0]["head"], "Rolf")
        got = await again.ask("join", id=cid, member=who(1), n=1)
        self.assertEqual(got["caravan"]["head"], "Mira")
        self.assertTrue((await again.ask("setout"))["leads"])
        self.assertTrue((await again.ask("save", **saved(caravan(1), 1)))["kept"])
        again.close()
        await asyncio.sleep(0.1)
        self.assertTrue((await b.ask("setout"))["leads"])                                   # this time a friend goes on
        late = await self.peer()
        self.assertEqual((await late.ask("join", id=cid, member=who(1), n=1))["caravan"]["head"], "Rolf")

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

    async def test_the_host_changes_the_options(self):
        a, b = await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1))
        first = await a.ask("join", id=cid, member=who(1))
        self.assertEqual([first["copy"][k] for k in cs.RULES], [0, 0, 4, 1, 100, 100])            # a copy from before there were any
        await b.ask("join", id=cid, member=who(2, "Tom"))
        refused = await b.ask("rules", moogle=0)
        self.assertFalse(refused["ok"]); self.assertIn("Mira", refused["error"])
        for bad in ({"loot": 2}, {"circle": 201}, {"circle": 99}, {"pace": 0}, {"moogle": 2}, {"moogle": True}, {"limit": 1}, {"limit": 5}, {"prizes": "1"}):
            self.assertFalse((await a.ask("rules", **bad))["ok"], bad)
        self.assertEqual([self.s.caravans[cid][k] for k in cs.RULES], [0, 0, 4, 1, 100, 100])
        b.events.clear()
        self.assertTrue((await a.ask("rules", moogle=0, circle=150, pace=200, limit=2, prizes=1, loot=1))["ok"])
        await b.ask("ping")
        told = [e["caravan"] for e in b.events if e["ev"] == "members"][-1]
        self.assertEqual([told[k] for k in cs.RULES], [1, 1, 2, 0, 150, 200])
        self.assertEqual([(await b.ask("setout"))["ok"], (await a.ask("setout"))["ok"]], [False, True])
        copy = (await b.ask("setout"))["copy"]                                                  # and on the way
        self.assertEqual([copy[k] for k in cs.RULES], [1, 1, 2, 0, 150, 200])
        self.assertTrue((await a.ask("rules", moogle=1))["ok"])
        self.assertEqual([self.s.caravans[cid][k] for k in cs.RULES], [1, 1, 2, 1, 150, 200])
        b.close(); await asyncio.sleep(0.05)
        c = await self.peer()
        self.assertFalse((await c.ask("rules", moogle=0))["ok"])                                # with no caravan at all

    async def test_the_limit_cannot_go_below_who_is_there(self):
        a, b, c = await self.peer(), await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1))
        for n, p in enumerate((a, b, c)):
            await p.ask("join", id=cid, member=who(n + 1, "Mira" + "abc"[n]))
        self.assertFalse((await a.ask("rules", limit=2))["ok"])
        self.assertTrue((await a.ask("rules", limit=3))["ok"])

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
        for area, scene in (("river_0/23", "river_0"), ("river_1/5", "river_1"), ("", ""), ("world/0", "")):
            a.tell("at", a=area, t=1, p=[[0]] if area else [])
            await a.ask("ping"); await b.ask("ping")
            self.assertEqual(where(), scene)
            self.assertEqual([e["caravan"]["map"] for e in b.events if e["ev"] == "members"][-1], area == "world/0")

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
        for n, limit in ((7, 4), (8, 3)):
            a, b = await self.peer(), await self.peer()
            await self.travel(a, 1, "Mira", caravan(n, limit=limit)); await self.travel(b, 2, "Tom", caravan(n, limit=limit))
            for p in (a, b):
                p.tell("at", a="river_0/1", t=1, p=[[1], [2], [3], [4]], n=4)
                await p.ask("ping")
            here = [c for c in self.s.clients if c.caravan]
            self.assertEqual((sum(c.size for c in here), sum(c.players for c in here)), (limit, limit))
            await a.ask("leave"); await b.ask("leave")

    async def row(self, p):
        return next((c["players"], c["limit"], c["choosing"]) for c in (await p.ask("list"))["caravans"])

    async def test_the_creator_chooses_how_many_may_play(self):
        a, b, c = await self.peer(), await self.peer(), await self.peer()
        for bad in (0, 1, 5, 16, "3", None, True):
            self.assertFalse((await a.ask("open", copy=caravan(5, limit=bad)))["ok"], bad)
        cid = await self.open(a, caravan(1, limit=2))
        joined = await a.ask("join", id=cid, member=who(1))
        self.assertEqual((joined["copy"]["limit"], joined["caravan"]["limit"], joined["caravan"]["players"]), (2, 2, 1))
        self.assertTrue((await b.ask("join", id=cid, member=who(2)))["ok"])
        self.assertEqual(await self.row(c), (2, 2, 0))
        self.assertIn("full", (await c.ask("join", id=cid, member=who(3)))["error"])
        self.assertEqual(len(self.s.caravans[cid]["members"]), 2)
        await b.ask("leave")
        self.assertTrue((await c.ask("join", id=cid, member=who(3)))["ok"])
        old = await self.open(b, caravan(2))                                        # a copy from before there was a limit
        self.assertEqual((await b.ask("join", id=old, member=who(2)))["caravan"]["limit"], 4)

    async def test_whoever_chooses_a_character_has_a_place(self):
        a, b, c = await self.peer(), await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1, limit=2))
        self.assertTrue((await b.ask("hold", id=cid))["ok"])                        # before anybody has joined
        self.assertTrue((await a.ask("hold", id=cid))["ok"])
        self.assertIn("full", (await c.ask("hold", id=cid))["error"])
        self.assertIn("full", (await c.ask("join", id=cid, member=who(3)))["error"])
        self.assertTrue((await a.ask("join", id=cid, member=who(1)))["ok"])
        self.assertEqual(await self.row(c), (2, 2, 1))
        await b.ask("hold")                                                         # steps back
        self.assertEqual(await self.row(c), (1, 2, 0))
        self.assertEqual([e["caravan"]["players"] for e in a.events if e["ev"] == "members"] , [])
        await a.ask("ping")
        self.assertEqual([e["caravan"]["players"] for e in a.events if e["ev"] == "members"][-1], 1)
        await b.ask("hold", id=cid)
        b.close()                                                                   # or the window is closed
        await asyncio.sleep(0.05)
        self.assertEqual(await self.row(c), (1, 2, 0))
        self.assertTrue((await c.ask("hold", id=cid))["ok"])
        before, cs.CHOOSING = cs.CHOOSING, -1
        self.s.expire(); cs.CHOOSING = before
        self.assertEqual(await self.row(c), (1, 2, 0))
        for bad in (5, "x", [], {}, cid + "0"):
            self.assertTrue((await c.ask("hold", id=bad))["ok"])
        self.assertEqual(await self.row(c), (1, 2, 0))

    async def test_a_locked_caravan_keeps_places_for_those_with_the_password(self):
        a, b = await self.peer(), await self.peer()
        salt = "ab" * 16
        key = hashlib.pbkdf2_hmac("sha256", b"moogle", bytes.fromhex(salt), 1000)
        cid = await self.open(a, caravan(1, salt=salt, key=key.hex()))
        proof = lambda c: hmac.new(key, bytes.fromhex(c["nonce"]), hashlib.sha256).hexdigest()
        await a.ask("join", id=cid, member=who(1), proof=proof(await a.ask("challenge", id=cid)))
        self.assertTrue((await b.ask("hold", id=cid))["password"])
        self.assertEqual(await self.row(b), (1, 4, 0))
        await b.ask("challenge", id=cid)
        self.assertIn("password", (await b.ask("hold", id=cid, proof="00" * 32))["error"])
        self.assertTrue((await b.ask("hold", id=cid, proof=proof(await b.ask("challenge", id=cid))))["ok"])
        self.assertEqual(await self.row(b), (2, 4, 1))

    async def test_players_on_one_pc_need_places_too(self):
        a, b, c = await self.peer(), await self.peer(), await self.peer()
        cid = await self.open(a, caravan(1, limit=3))
        self.assertFalse((await a.ask("places", n=2))["ok"])                        # has not joined
        await a.ask("join", id=cid, member=who(1)); await b.ask("join", id=cid, member=who(2))
        self.assertTrue((await a.ask("places", n=2))["ok"])
        self.assertEqual(await self.row(c), (3, 3, 0))                              # counts at once
        self.assertIn("full", (await b.ask("places", n=2))["error"])
        self.assertIn("full", (await c.ask("hold", id=cid))["error"])
        a.tell("at", a="", t=0, p=[], n=1, s=0, w=[], b=1)                          # player 2 is choosing a character
        await a.ask("places", n=2)
        a.tell("at", a="", t=0, p=[], n=2, s=0, w=[], b=0)                          # and is there
        self.assertIn("full", (await a.ask("places", n=3))["error"])
        await a.ask("setout")
        a.tell("at", a="world/0", t=1, p=[], n=2, s=0)
        await a.ask("ping")
        self.assertEqual(await self.row(c), (3, 3, 0))
        a.tell("at", a="world/0", t=1, p=[], n=1, s=0)
        await a.ask("places", n=1)
        self.assertEqual(await self.row(c), (2, 3, 0))
        for bad in (0, 5, "2", None, True):
            self.assertFalse((await a.ask("places", n=bad))["ok"], bad)
        self.assertTrue((await b.ask("places", n=2))["ok"])
        next(x for x in self.s.clients if x.grant[0] == 2).grant = (2, 0)           # it never said that somebody is there
        self.assertEqual(await self.row(c), (2, 3, 0))

    async def test_older_games_cannot_bring_too_many(self):
        cid, a, b = await self.together()                                           # these do not ask for places
        b.tell("at", a="", t=0, p=[], n=4, s=0, w=[], b=0)
        await b.ask("ping")
        self.assertEqual(await self.row(b), (4, 4, 0))
        self.assertIn("4 players", (await b.ask("setout"))["error"])
        self.assertTrue((await a.ask("setout"))["ok"])
        b.tell("at", a="", t=0, p=[], n=3, s=0, w=[], b=0)
        await b.ask("ping")
        self.assertTrue((await b.ask("setout"))["ok"])

    async def test_a_lost_traveller_keeps_the_place(self):
        cid, a, b = await self.together()
        self.s.caravans[cid]["limit"] = 2
        await a.ask("setout"); await b.ask("setout")
        lost = next(c for c in self.s.clients if c.uid == who(2)["uid"])
        b.close()
        await asyncio.sleep(0.1)
        self.s.kept[cid][lost.uid] = self.s.kept[cid][lost.uid][:2] + ("elsewhere",)      # the test is one address only
        c = await self.peer()
        self.assertEqual(await self.row(c), (2, 2, 0))
        self.assertIn("full", (await c.ask("join", id=cid, member=who(3)))["error"])
        self.assertTrue((await c.ask("join", id=cid, member=who(2)))["ok"])         # the same character
        self.assertEqual(self.s.taken(cid), 2)
        await c.ask("setout"); await c.ask("leave")                                 # leaving by themselves is different
        self.assertEqual(self.s.taken(cid), 1)
        self.s.kept[cid] = {"x": (1, 0, "elsewhere")}
        self.s.expire()
        self.assertEqual((self.s.kept, self.s.taken(cid)), ({}, 1))

    async def test_the_map_shows_other_caravans_and_who_plays_where(self):
        self.s.max_players = 9
        a, b, c = await self.peer(), await self.peer(), await self.peer()
        await self.travel(a, 1, "Mira", caravan(1)); await self.travel(b, 2, "Rolf", caravan(2, "Alfi")); await self.travel(c, 3, "Tom", caravan(1))
        async def on_map(p, cart, **kw):
            p.tell("at", a="world/0", t=1, p=[], n=1, s=1, m=cart, **kw); await p.ask("ping")
        def news(p):
            p.events.clear(); self.s.tell_map()
        async def heard(p):
            await p.ask("ping"); return [e for e in p.events if e["ev"] == "map"]
        await on_map(a, [2290, 7099, 4741, -215, 0, 0]); await on_map(b, [1221, 7479, 4492, 0, 0, -1])
        news(a)
        self.assertEqual(await heard(a), [{"ev": "map", "c": [{"c": cs.door_of(caravan(2)["id"]), "n": "Alfi", "w": "", "m": [1221, 7479, 4492, 0, 0, -1]}], "h": {}}])
        news(a); self.assertEqual(await heard(a), [])                                     # nothing new
        b.tell("at", a="river_0/2", t=2, p=[], n=2, s=1); c.tell("at", a="river_1/2", t=2, p=[], n=1, s=1); await b.ask("ping"); await c.ask("ping")
        b.events.clear(); c.events.clear(); news(a)
        self.assertEqual([(e["c"][0]["w"], e["c"][0]["m"][:3], e["h"]) for e in await heard(a)], [("river_0", [1221, 7479, 4492], {"river_0": 2, "river_1": 1})])
        self.assertEqual((await heard(b), await heard(c)), ([], []))                     # not on the map
        for junk in ("x", [1, 2], [1, 2, 3, 4, 5, 1.5], [1, 2, 3, 4, 5, 1 << 40], [True] * 6):
            await on_map(a, junk)
        self.assertEqual(next(x for x in self.s.clients if x.name == "Mira").cart, [2290, 7099, 4741, -215, 0, 0])
        await b.ask("leave")
        news(a)
        self.assertEqual([(e["c"], e["h"]) for e in await heard(a)], [([], {"river_1": 1})])

    async def test_the_map_shows_the_nearest(self):
        self.s.max_players = self.s.max_caravans = 40
        a = await self.peer(); await self.travel(a, 1, "Mira", caravan(1))
        a.tell("at", a="world/0", t=1, p=[], n=1, s=1, m=[0, 0, 0, 0, 0, 0]); await a.ask("ping")
        for i in range(2, 30):
            b = await self.peer(); await self.travel(b, i, "Rolf", caravan(i))
            b.tell("at", a="world/0", t=1, p=[], n=1, s=1, m=[(40 - i) * 10, 0, 0, 0, 0, 0]); await b.ask("ping")
        a.events.clear(); self.s.tell_map(); await a.ask("ping")
        seen = [r["m"][0] for r in [e for e in a.events if e["ev"] == "map"][-1]["c"]]
        self.assertEqual(seen, [(40 - i) * 10 for i in range(29, 29 - cs.MAP_MOST, -1)])

    def test_limits_count_a_whole_ipv6_network(self):
        self.assertEqual(cs.network("2001:db8:1:2::5"), cs.network("2001:db8:1:2:ffff::1"))
        self.assertNotEqual(cs.network("2001:db8:1:2::5"), cs.network("2001:db8:1:3::5"))
        self.assertEqual(cs.network("::ffff:10.0.0.1"), "10.0.0.1")
        self.assertIn(cs.network("::1"), cs.HERE)


def actor(name, hp):
    return [0, 100, 0, 0, 0, 0, 0, 1000, "idle", 100, 1, 0, 0, 0, 0, 0xFFFFFFFF, hp, 8, name, 0]


class AdminMeeting(Meeting):

    async def asyncSetUp(self):
        await super().asyncSetUp()
        self.folder = tempfile.TemporaryDirectory()
        said, cs.log = cs.log, lambda line: self.said.append(line)
        self.said = []
        self.admin = admin_web.Admin(self.s, cs, self.folder.name, 90)
        cs.log = said
        self.password = next(l for l in self.said if "password" in l).split("password ")[1].split(" ")[0]
        self.web = await asyncio.start_server(self.admin.serve, "127.0.0.1", 0, limit=16 * 1024)
        self.cookie = ""

    async def asyncTearDown(self):
        self.web.close()
        await super().asyncTearDown()
        if self.admin.journal.file:
            self.admin.journal.file.close()
        self.folder.cleanup()

    async def http(self, path, body=None, headers="X-Admin: 1\r\n", raw=None):
        r, w = await asyncio.open_connection("127.0.0.1", self.web.sockets[0].getsockname()[1])
        data = json.dumps(body).encode() if body is not None else b""
        w.write(raw or f"{'POST' if body is not None else 'GET'} {path} HTTP/1.1\r\nHost: x\r\nCookie: {self.cookie}\r\n{headers}Content-Length: {len(data)}\r\n\r\n".encode() + data)
        head, _, body = (await asyncio.wait_for(r.read(), 10)).partition(b"\r\n\r\n")
        w.close()
        head = head.decode()
        return int(head.split(" ")[1]) if head else 0, head, body

    async def log_in(self, **kw):
        status, head, _ = await self.http("/api/login", dict({"password": self.password, "stay": True}, **kw))
        if status == 200:
            self.cookie = head.split("Set-Cookie: ")[1].split(";")[0]
        return status

    async def get(self, path):
        status, _, body = await self.http(path)
        self.assertEqual(status, 200, body)
        return json.loads(body)

    def told(self, **want):
        return [(l["who"], l["w"]) for l in self.admin.journal.recent if all(l[k] == v for k, v in want.items())]


class AdminPage(AdminMeeting):
    """The log, the bans and the page itself, over real connections."""

    async def test_the_log_tells_a_journey(self):
        cid, a, b = await self.together()
        for p in (a, b):
            await p.ask("setout")
        a.tell("at", a="world/0", t=1, p=[], n=1, s=0)
        for p, name in ((a, "Mira"), (b, "Rolf")):
            for area in ("river_0/23", "", "river_0/23", "river_1/5", "river_0/23", "river_1/5"):
                p.tell("at", a=area, t=1, p=[actor(name, 8)] if area else [], n=1, s=2)
        for hp in (8, 0, 0, 4):
            b.tell("at", a="river_1/5", t=2, p=[actor("Rolf", hp)], n=1, s=2)
        for p in (a, b, a):                                       # a game says it itself, an older one only in its prizes
            await p.ask("ping")
            p.tell("tell", m={"a": "river_1/5", "L": "done"} if p is a else {"a": "river_1/5", "pz": {"r": True}})
        await b.ask("leave"); a.close()
        await asyncio.sleep(0.1)
        self.assertEqual(self.told(k="join"), [("Mira", "joined"), ("Rolf", "joined")])
        self.assertEqual([w for who_, w in self.told(k="area") if who_ == "Mira"],
                         ["set out", "is on the world map", "entered River Belle Path", "reached part 2 of River Belle Path"])
        self.assertEqual(self.told(k="fall"), [("Rolf", "fell in River Belle Path"), ("Rolf", "got up again in River Belle Path")])
        self.assertEqual(self.told(k="clear"), [("Mira, Rolf", "completed River Belle Path (year 1)")])
        self.assertEqual([(n, w.split(" after")[0]) for n, w in self.told(k="leave")], [("Rolf", "left"), ("Mira", "quit the game")])
        self.assertEqual({l["c"] for l in self.admin.journal.recent if l["k"] != "admin"}, {cid})

    async def test_the_next_level_counts_again(self):
        a = await self.peer()
        await self.travel(a, 1, "Mira", caravan(1))
        for area in ("river_1/5", "village_0/1", "mine_3/1", "world/0"):       # towns are not completed
            a.tell("at", a=area, t=1, p=[actor("Mira", 8)] if area != "world/0" else [])
            a.tell("tell", m={"a": area, "L": "done"})
        await a.ask("ping")
        self.assertEqual([w for _, w in self.told(k="clear")], ["completed River Belle Path (year 1)", "completed the Mine of Cathuriges (year 1)"])

    async def test_nobody_can_fill_the_log(self):
        a = await self.peer()
        await self.travel(a, 1, "Mira", caravan(1))
        for i in range(400):
            a.tell("at", a=f"x{i}\u3042<b>_0/1", t=1, p=[["x"], [0] * 19, None, {}, actor("M", 8)][:4])
        await a.ask("ping")
        lines = list(self.admin.journal.recent)
        self.assertLess(len(lines), cs.NEWS_BURST + 5)
        self.assertEqual(sum("too many" in l["w"] for l in lines), 1)
        self.assertTrue(all(ord(c) < 127 for l in lines for c in l["w"]))

    async def test_the_log_outlives_the_server(self):
        j = self.admin.journal
        j.add("join", "joined", "c1", "Tipa", "Mira", "10.0.0.1")
        with open(os.path.join(self.folder.name, "events-2020-01-01.jsonl"), "w") as f:
            f.write("{}\n[]\n{\"id\":")
        with open(os.path.join(self.folder.name, j.files()[-1]), "a") as f:
            f.write('{"id":5,"k":')
        again = admin_web.Journal(self.folder.name, 90, cs.log)
        self.assertEqual([l["who"] for l in again.recent], ["Mira"])
        self.assertEqual(again.caravans["c1"]["who"], ["Mira"])
        again.add("leave", "left")
        again.file.close()
        self.assertEqual(len(again.files()), 1)                                 # the old day is gone

    async def test_old_lines_are_found_in_pages(self):
        keep, admin_web.KEEP = admin_web.KEEP, 50
        try:
            j = self.admin.journal = admin_web.Journal(self.folder.name, 90, cs.log)
            for i in range(230):
                j.add("area", f"line {i}", "c%d" % (i % 2), "Tipa", "Mira", "10.0.0.1")
            await self.log_in()
            for ask, want in (("", [i for i in range(230)]), ("&c=c1", [i for i in range(230) if i % 2]), ("&q=LINE%2022", [22, *range(220, 230)]), ("&k=clear", [])):
                got, before = [], ""
                while True:
                    r = await self.get(f"/api/logs?n=7{ask}{before}")
                    got = [int(l["w"].split()[1]) for l in r["lines"] if l["k"] == "area"] + got
                    if not r["more"]:
                        break
                    before = f"&before={r['lines'][0]['id']}"
                self.assertEqual(got, want)
            r = await self.get(f"/api/logs?after={j.recent[-3]['id']}")
            self.assertEqual(len(r["lines"]), 2)
        finally:
            j.file.close()
            admin_web.KEEP = keep

    async def test_the_page_needs_the_password(self):
        self.assertIn(b"<!DOCTYPE html>", (await self.http("/"))[2])
        for path, body in (("/api/state", None), ("/api/logs", None), ("/api/stats", None), ("/api/clearstats", {}), ("/api/ban", {"address": "10.0.0.1"}), ("/api/kick", {"id": "x"}), ("/api/password", {"old": "x", "new": "y"})):
            self.assertEqual((await self.http(path, body))[0], 401, path)
        self.assertEqual(self.admin.bans.list, [])
        self.assertEqual((await self.http("/api/login", {"password": self.password}, headers=""))[0], 403)      # another site's form
        self.assertEqual(await self.log_in(password="wrong"), 400)
        self.assertEqual(await self.log_in(), 200)
        self.assertEqual((await self.get("/api/state"))["players"], 0)
        with open(os.path.join(self.folder.name, "admin.json")) as f:
            held = f.read()
        self.assertNotIn(self.password, held); self.assertNotIn(self.cookie.split("=")[1], held)
        self.assertTrue(admin_web.Login(os.path.join(self.folder.name, "admin.json"), cs.log).knows(self.cookie.split("=")[1]))     # after a restart
        before = self.cookie
        self.assertEqual((await self.http("/api/password", {"old": "wrong", "new": "longenough"}))[0], 400)
        status, head, _ = await self.http("/api/password", {"old": self.password, "new": "longenough"})
        self.assertEqual(status, 200)
        self.assertEqual((await self.http("/api/state"))[0], 401)                 # the old cookie is worth nothing now
        self.cookie = head.split("Set-Cookie: ")[1].split(";")[0]
        await self.get("/api/state")
        await self.http("/api/logout", {})
        self.assertEqual((await self.http("/api/state"))[0], 401)
        self.assertNotEqual(before, self.cookie)
        codes = await asyncio.gather(*(self.log_in(password="wrong") for _ in range(12)))
        self.assertEqual(set(codes), {400})
        self.assertEqual(await self.log_in(password="longenough"), 400)           # locked
        self.assertEqual((await self.http("/api/login", {"password": "longenough"}, headers="X-Admin: 1\r\nX-Forwarded-For: 10.9.9.9\r\nX-Forwarded-Proto: https\r\n"))[0], 200)

    async def test_junk_does_not_hurt_the_page(self):
        await self.log_in()
        for raw in (b"\r\n\r\n", b"GET\r\n\r\n", b"PUT / HTTP/1.1\r\n\r\n", b"POST /api/ban HTTP/1.1\r\nX-Admin: 1\r\nContent-Length: 99999\r\n\r\n",
                    b"POST /api/login HTTP/1.1\r\nX-Admin: 1\r\nContent-Length: 2\r\n\r\n[]", b"GET /../admin.json HTTP/1.1\r\n\r\n"):
            self.assertIn((await self.http("", raw=raw))[0], (400, 403, 404, 413), raw)
        for path, body in (("/api/ban", {}), ("/api/ban", {"address": 5}), ("/api/ban", {"address": "10.0.0.1", "minutes": -1}), ("/api/ban", {"address": "*"}), ("/api/kick", {"id": "x"}), ("/api/serve", {})):
            self.assertIn((await self.http(path, body))[0], (400, 404), body)
        await self.get("/api/logs?after=x&before=-1&n=99999999999999999999&k=,,")
        await self.get("/api/state")

    async def test_the_page_shows_who_is_there_but_no_secrets(self):
        cid, a, b = await self.together()
        lys = {"name": "Lys", "tribe": 2, "gender": 1, "look": 3}
        b.tell("at", a="", t=0, p=[], n=2, s=0, w=[lys])
        await a.ask("setout")
        a.tell("at", a="gob_1/2", t=1, p=[actor("Mira", 8)], n=1, s=1)
        await a.ask("ping"); await b.ask("ping")
        await self.log_in()
        s = await self.get("/api/state")
        self.assertEqual((s["players"], s["pcs"], len(s["caravans"])), (3, 2, 1))
        c = s["caravans"][0]
        self.assertEqual((c["id"], c["name"], c["players"], c["where"]), (cid, "Tipa", 3, "Goblin Wall"))
        self.assertEqual({(m["now"]["name"], m["now"]["where"], m["now"]["ip"]) for m in c["members"]}, {("Mira", "Goblin Wall", "127.0.0.1"), ("Rolf + Lys", "In camp".lower(), "127.0.0.1")})
        text = json.dumps(s)
        for secret in (caravan(1)["id"], who(1)["uid"], who(2)["uid"]):
            self.assertNotIn(secret, text)

    async def test_a_banned_address_is_disconnected_and_stays_out(self):
        cid, a, b = await self.together()
        await self.log_in()
        self.assertEqual((await self.http("/api/ban", {"address": "127.0.0.*", "minutes": 5, "reason": "tests"}))[0], 200)
        rest = await asyncio.wait_for(a.r.read(), 5)
        self.assertEqual([json.loads(l)["why"] for l in rest.splitlines() if b'"bye"' in l], [cs.BANNED])
        await asyncio.sleep(0.05)
        self.assertEqual(self.s.clients, set())
        for _ in range(3):
            c = await self.peer(greet=False)
            got = await c.ask("status", n=4)
            self.assertEqual((got["ok"], got["error"], got["n"]), (False, cs.BANNED, 4))
            self.assertEqual(await asyncio.wait_for(c.r.read(), 5), b"")
        self.assertEqual(sum("turned away" in w for _, w in self.told(k="ban")), 1)
        self.assertEqual([w.split(" after")[0] for _, w in self.told(k="leave")], ["was banned"] * 2)
        again = admin_web.Bans(os.path.join(self.folder.name, "bans.json"))
        self.assertTrue(again.hit("127.0.0.1"))                                   # after a restart
        self.assertEqual((await self.http("/api/unban", {"address": (await self.get("/api/state"))["bans"][0]["address"]}))[0], 200)
        self.assertTrue((await (await self.peer()).ask("status"))["ok"])

    async def test_the_statistics_count_logins_and_players(self):
        cid, a, b = await self.together()
        b.tell("at", a="", t=0, p=[], n=3, s=0)
        await b.ask("leave")
        await b.ask("join", id=cid, member=who(2, "Rolf"))                        # back at once: the same visit
        await b.ask("leave")
        self.admin.stats.left.clear()                                            # later
        await b.ask("join", id=cid, member=who(2, "Rolf"))
        await self.log_in()
        want = {"logins": 3, "players": 2, "addresses": 1, "caravans": 1, "peak": 4}
        for again in range(2):
            s = await self.get("/api/stats")
            for p in s["periods"] + s["days"]:
                self.assertEqual({k: p[k] for k in want}, want)
            self.admin.stats = admin_web.Stats(self.admin.stats.path, cs.log)     # after a restart
        c = (await self.get("/api/state"))["caravans"][0]
        self.assertEqual((c["logins"], c["unique"]), (3, 2))
        with open(self.admin.stats.path) as f:
            held = f.read()
        self.assertNotIn(who(1)["uid"], held); self.assertNotIn("127.0.0.1", held)
        self.assertEqual((await self.http("/api/clearstats", {}))[0], 200)
        s = await self.get("/api/stats")
        self.assertEqual((s["periods"][3]["logins"], s["periods"][3]["peak"]), (0, self.admin.players()))

    def test_statistics_of_other_days(self):
        path, now = os.path.join(self.folder.name, "s.txt"), int(time.time())
        with open(path, "w") as f:
            f.write(f"start {now - 9000000} 00\n" + "".join(f"login {now - d * 86400} {w} ad c1\n" for d, w in ((40, "a"), (20, "a"), (20, "b"), (3, "b"), (0, "c"))) + f"peak {now - 40 * 86400} 9\npeak x\nlogin {now} c")
        s = admin_web.Stats(path, cs.log)
        s.note("login", now, "d", "ad", "c1")                                      # after a line that was cut off
        s = admin_web.Stats(path, cs.log).show()
        self.assertEqual([(p["logins"], p["players"], p["peak"]) for p in s["periods"]], [(2, 2, 0), (3, 3, 0), (5, 4, 0), (6, 4, 9)])
        self.assertEqual(len(s["days"]), 4)

    async def test_a_disconnected_player_may_come_back(self):
        cid, a, b = await self.together()
        await self.log_in()
        there = next(m["now"]["id"] for m in (await self.get("/api/state"))["caravans"][0]["members"] if m["name"] == "Rolf")
        self.assertEqual((await self.http("/api/kick", {"id": there}))[0], 200)
        self.assertIn(b'"bye"', await asyncio.wait_for(b.r.read(), 5))
        self.assertTrue((await a.ask("ping"))["ok"])
        self.assertTrue((await (await self.peer()).ask("join", id=cid, member=who(2, "Rolf")))["joined"])

    def test_what_a_ban_covers(self):
        path = os.path.join(self.folder.name, "b.json")
        bans = admin_web.Bans(path)
        for ban, hits, misses in (("10.1.2.3", ["10.1.2.3"], ["10.1.2.4", "?", "2001:db8::/64"]), ("10.1.2.*", ["10.1.2.200"], ["10.1.3.1"]), ("10.1.*", ["10.1.9.9"], ["10.2.0.0"]),
                                  ("10.1.2.0/30", ["10.1.2.3"], ["10.1.2.4"]), ("::ffff:10.1.2.3", ["10.1.2.3"], ["10.1.2.2"]),
                                  ("2001:db8:1:2::5", [cs.network("2001:db8:1:2:ffff::1")], [cs.network("2001:db8:1:3::5")])):
            address = bans.add(ban, 0, "")["address"]
            self.assertTrue(all(bans.hit(h) for h in hits), ban)
            self.assertFalse(any(bans.hit(m) for m in misses), ban)
            self.assertTrue(admin_web.Bans(path).hit(hits[0]))
            self.assertTrue(bans.lift(address))
        for bad in ("", "*", "0.0.0.0/0", "::/0", "10.1.2", "300.1.1.*", "example.org", "10.0.0.1; x"):
            self.assertRaises(admin_web.Wrong, bans.add, bad, 0, "")
        bans.add("10.1.2.3", 1, "")
        bans.list[0]["until"] = int(time.time()) - 1
        self.assertIsNone(bans.hit("10.1.2.3"))


class TwoServers(AdminMeeting):
    """One admin's page for two servers: this one asks the other, over real connections."""

    async def asyncSetUp(self):
        await super().asyncSetUp()
        self.far = cs.Server("Far away", 16, 50)
        self.far_folder = tempfile.TemporaryDirectory()
        key = "k" * 40
        admin_web.write(os.path.join(self.far_folder.name, "servers.json"), {"key": key})
        said, cs.log = cs.log, lambda line: None
        self.far_admin = admin_web.Admin(self.far, cs, self.far_folder.name, 90)
        cs.log = said
        self.far_web = await asyncio.start_server(self.far_admin.serve, "127.0.0.1", 0, limit=16 * 1024)
        self.port = self.far_web.sockets[0].getsockname()[1]
        self.admin.key = key
        self.admin.others = [admin_web.Other(f"http://127.0.0.1:{self.port}", key)]

    async def asyncTearDown(self):
        self.far_web.close()
        self.admin.others[0].hang_up()
        await super().asyncTearDown()
        if self.far_admin.journal.file:
            self.far_admin.journal.file.close()
        self.far_folder.cleanup()

    async def test_one_login_shows_and_changes_both(self):
        for path in ("/api/servers", "/api/at/1/state"):
            self.assertEqual((await self.http(path))[0], 401)
        self.assertEqual((await self.http("/api/at/1/ban", {"address": "10.0.0.9"}))[0], 401)
        self.assertEqual(self.far_admin.bans.list, [])
        await self.log_in()
        self.assertEqual([(s["name"], s["there"]) for s in (await self.get("/api/servers"))["servers"]], [(self.s.name, True), ("Far away", True)])
        self.assertEqual((await self.get("/api/at/1/state"))["name"], "Far away")
        self.assertEqual((await self.get("/api/state"))["name"], self.s.name)
        self.assertEqual((await self.http("/api/at/1/ban", {"address": "10.0.0.9", "reason": "test"}))[0], 200)
        self.assertEqual(([b["address"] for b in self.far_admin.bans.list], self.admin.bans.list), (["10.0.0.9"], []))
        self.assertEqual(len((await self.get("/api/at/1/logs?k=ban&q=10.0.0.9"))["lines"]), 1)
        self.assertEqual(len((await self.get("/api/at/1/logs?k=ban&q=nobody"))["lines"]), 0)
        self.assertIn("periods", await self.get("/api/at/1/stats"))
        status, _, body = await self.http("/api/at/1/unban", {"address": "10.0.0.8"})
        self.assertEqual((status, json.loads(body)["error"]), (400, "That ban is gone already."))
        for path in ("/api/at/0/state", "/api/at/2/state", "/api/at/1/servers", "/api/at/1/brief"):
            self.assertEqual((await self.http(path))[0], 404, path)
        for what in ("login", "logout", "password"):
            self.assertEqual((await self.http("/api/at/1/" + what, {"password": "x"}))[0], 404, what)

    async def test_the_key_opens_only_what_the_other_page_needs(self):
        here, self.web = self.web, self.far_web
        try:
            good, bad = "X-Admin: 1\r\nX-Servers-Key: " + "k" * 40 + "\r\n", "X-Admin: 1\r\nX-Servers-Key: nope\r\n"
            self.assertEqual((await self.http("/api/state", headers=good))[0], 200)
            for headers in (bad, "X-Servers-Key: \r\n", ""):
                self.assertEqual((await self.http("/api/state", headers=headers))[0], 401)
            for what in ("login", "logout", "password"):
                self.assertEqual((await self.http("/api/" + what, {"password": "x"}, headers=good))[0], 403, what)
            self.assertEqual((await self.http("/api/at/1/state", headers=good))[0], 403)
            self.assertEqual((await self.http("/api/servers", headers=good))[0], 403)
            self.far_admin.key = ""                                                # no file, no way in
            self.assertEqual((await self.http("/api/state", headers="X-Servers-Key: \r\n"))[0], 401)
        finally:
            self.web = here

    async def test_a_silent_server_does_not_stop_the_page(self):
        await self.log_in()
        other = self.admin.others[0]
        await self.get("/api/servers")
        self.far_admin.key = "another" * 6
        status, _, body = await self.http("/api/at/1/state")
        self.assertEqual((status, b"does not accept the key" in body), (502, True))
        self.far_web.close()
        for _ in range(2):                                                         # the second one does not even try
            status, _, body = await self.http("/api/at/1/state")
            self.assertEqual((status, json.loads(body)["error"]), (502, "Far away does not answer."))
        self.assertEqual([s["there"] for s in (await self.get("/api/servers"))["servers"]], [True, False])
        self.assertEqual((await self.get("/api/state"))["name"], self.s.name)
        self.far_admin.key = self.admin.key
        self.far_web = await asyncio.start_server(self.far_admin.serve, "127.0.0.1", self.port, limit=16 * 1024)
        other.silent = 0
        self.assertEqual((await self.get("/api/at/1/state"))["name"], "Far away")


class PublicPage(Meeting):
    async def asyncSetUp(self):
        await super().asyncSetUp()
        self.page = public_web.Public(self.s, cs, 27440)
        self.web = await asyncio.start_server(self.page.serve, "127.0.0.1", 0, limit=16 * 1024)

    async def asyncTearDown(self):
        self.web.close()
        await super().asyncTearDown()

    async def http(self, path, body=None, kind="application/json", ip="10.0.0.1"):
        r, w = await asyncio.open_connection("127.0.0.1", self.web.sockets[0].getsockname()[1])
        data = json.dumps(body).encode() if body is not None else b""
        w.write(f"{'GET' if body is None else 'POST'} {path} HTTP/1.1\r\nX-Forwarded-For: {ip}\r\nContent-Type: {kind}\r\nContent-Length: {len(data)}\r\n\r\n".encode() + data)
        head, _, rest = (await asyncio.wait_for(r.read(), 10)).partition(b"\r\n\r\n")
        w.close()
        return int(head.split()[1]), rest

    async def locked(self):
        salt = "ab" * 16
        a = await self.peer()
        cid = await self.open(a, caravan(1, salt=salt, key=hashlib.pbkdf2_hmac("sha256", b"moogle & co", bytes.fromhex(salt), 100000).hex()))
        nonce = (await a.ask("challenge", id=cid))["nonce"]
        proof = hmac.new(bytes.fromhex(self.s.caravans[cid]["key"]), bytes.fromhex(nonce), hashlib.sha256).hexdigest()
        self.assertTrue((await a.ask("join", id=cid, member=who(1), proof=proof))["joined"])
        return cid, a

    async def test_it_shows_the_list_and_no_secrets(self):
        cid, a = await self.locked()
        status, page = await self.http("/")
        self.assertEqual((status, b"Open caravans" in page), (200, True))
        s = json.loads((await self.http("/api/caravans"))[1])
        self.assertEqual((s["players"], s["version"], s["port"]), (1, cs.VERSION, 27440))
        self.assertEqual(s["caravans"], [{"id": cid, "name": "Tipa", "crest": 1, "locked": True, "players": 1, "limit": 4, "year": 1, "head": "Mira", "where": "In camp"}])
        text = json.dumps(s)
        for secret in (caravan(1)["id"], who(1)["uid"], "127.0.0.1", self.s.caravans[cid]["key"], "ab" * 16):
            self.assertNotIn(secret, text)
        await a.ask("setout")
        for area, where in (("gob_1/2", "Goblin Wall"), ("world/0", "On the way")):
            a.tell("at", a=area, t=1, p=[actor("Mira", 8)], n=1, s=1); await a.ask("ping")
            self.assertEqual(json.loads((await self.http("/api/caravans"))[1])["caravans"][0]["where"], where)

    async def test_it_checks_a_password_and_takes_no_place(self):
        cid, a = await self.locked()
        self.assertEqual((await self.http("/api/password", {"id": cid, "password": "moogle & co"}))[0], 200)
        self.assertEqual(self.s.taken(cid), 1)
        self.assertEqual(len(self.s.clients), 1)
        for bad in ({}, [], {"id": cid}, {"id": cid, "password": 5}, {"id": cid, "password": "x" * 25}, {"id": "nowhere", "password": "x"}):
            self.assertEqual((await self.http("/api/password", bad))[0], 400, bad)
        self.assertEqual((await self.http("/api/password", {"id": cid, "password": "moogle & co"}, kind="text/plain"))[0], 403)
        codes = [(await self.http("/api/password", {"id": cid, "password": "wrong"}))[0] for _ in range(10)]
        self.assertEqual(set(codes), {400})
        self.assertIn(b"Too many", (await self.http("/api/password", {"id": cid, "password": "moogle & co"}))[1])
        self.assertEqual((await self.http("/api/password", {"id": cid, "password": "moogle & co"}, ip="10.0.0.2"))[0], 200)
        self.s.banned = lambda host: host == "10.0.0.3"
        self.assertEqual((await self.http("/api/password", {"id": cid, "password": "moogle & co"}, ip="10.0.0.3"))[0], 403)

    async def ask(self, first, *headers):
        r, w = await asyncio.open_connection("127.0.0.1", self.web.sockets[0].getsockname()[1])
        w.write("\r\n".join([first + " HTTP/1.1", *headers, "", ""]).encode())
        head, _, body = (await asyncio.wait_for(r.read(), 10)).partition(b"\r\n\r\n")
        w.close()
        return head.decode(), body

    async def test_only_the_pages_of_the_other_servers_may_ask(self):
        friend = "https://play.example.org"
        self.page.others = public_web.sites(friend + "/, https://b.example.org:8443")
        self.assertEqual(json.loads((await self.http("/api/caravans"))[1])["others"], [friend, "https://b.example.org:8443"])
        self.assertIn(f"connect-src 'self' {friend} https://b.example.org:8443;", (await self.ask("GET /"))[0])
        for path in ("/api/caravans", "/api/ping"):
            self.assertIn("Access-Control-Allow-Origin: " + friend, (await self.ask("GET " + path, "Origin: " + friend))[0])
            for other in ("https://evil.example.org", "null", friend + ".evil.org"):
                self.assertNotIn("Access-Control", (await self.ask("GET " + path, "Origin: " + other))[0])
        before = await self.ask("OPTIONS /api/password", "Origin: " + friend, "Access-Control-Request-Method: POST")
        self.assertIn("204", before[0]); self.assertIn("Access-Control-Allow-Headers: Content-Type", before[0])
        self.assertNotIn("Access-Control", (await self.ask("OPTIONS /api/password", "Origin: https://evil.example.org"))[0])
        for bad in ("play.example.org", "https://play.example.org/page", "https://a.org; script-src *", "javascript:x"):
            with self.assertRaises(SystemExit):
                public_web.sites(bad)
        self.assertEqual(public_web.sites(""), [])

    async def test_the_other_servers_can_come_from_a_list_that_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "servers.txt")
            def put(text, at):
                with open(path, "w", encoding="utf-8") as f: f.write(text)
                os.utime(path, (at, at))
            async def others(): return json.loads((await self.http("/api/caravans"))[1])["others"]
            put(f"# ours\n\n{self.s.name} = own.example.org:27440\nNew York = ny.example.org:27440\n", 1000)
            self.page = public_web.Public(self.s, cs, 27440, "@" + path)
            self.web.close()
            self.web = await asyncio.start_server(self.page.serve, "127.0.0.1", 0)
            self.assertEqual(await others(), ["https://ny.example.org"])
            put("New York = ny.example.org\nFrankfurt = fra.example.org\n", 2000)
            self.assertEqual(await others(), ["https://ny.example.org", "https://fra.example.org"])
            self.assertIn("connect-src 'self' https://ny.example.org https://fra.example.org;", (await self.ask("GET /"))[0])
            put("Evil = a.org; script-src *\n", 3000)
            self.assertEqual(await others(), ["https://ny.example.org", "https://fra.example.org"])
            os.remove(path)
            self.assertEqual(len(await others()), 2)
            put("New York = ny.example.org\n", 4000)
            self.assertEqual(await others(), ["https://ny.example.org"])


if __name__ == "__main__":
    unittest.main()
