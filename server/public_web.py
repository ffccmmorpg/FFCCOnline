"""The caravan server's page for everybody: the caravans that are being played, how many are online, and links that join.

caravan_server.py starts it when --public-port is given; public.html beside this file is the page. It shows what the list in
the game shows, no addresses, and stores nothing. A password typed there is checked here. The link then opens the game, which
joins by itself: nobody gets a place in a caravan from this page.

It speaks plain HTTP and listens on this machine only, unless told otherwise: put a web server with HTTPS in front.
"""
import asyncio, json, os, re

CONNECTIONS = 64
MAX_BODY = 1024
LOCAL = ("127.0.0.1", "::1")
PAGE = ["Content-Type: text/html; charset=utf-8", "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"]


class Public:
    def __init__(self, server, cs, port):
        self.server, self.cs, self.port, self.open = server, cs, port, 0
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "public.html"), "rb") as f:
            self.page = f.read()

    def place(self, door):
        out = [c for c in self.server.travelling.get(door, []) if c.area]
        if not self.server.travelling.get(door):
            return "In camp"
        name = next((self.cs.place_name(c.area.split("/")[0]) for c in out if not self.cs.on_map(c.area)), "on the way")
        return name[:1].upper() + name[1:]

    def state(self):
        s, rows = self.server, []
        for c in s.op_list(None, {})["caravans"]:
            rows.append({**{k: c[k] for k in ("id", "name", "crest", "locked", "players", "limit", "year", "head")}, "where": self.place(c["id"])})
        return {"name": s.name, "version": self.cs.VERSION, "port": self.port, "max": s.max_players,
                "players": sum(c.players for c in s.clients if c.caravan), "caravans": rows}

    async def serve(self, reader, writer):
        """One request per connection."""
        self.open += 1
        try:
            if self.open <= CONNECTIONS:
                status, headers, body = await asyncio.wait_for(self.answer(reader, writer), 20)
                head = [f"HTTP/1.1 {status}", f"Content-Length: {len(body)}", "Connection: close", "Cache-Control: no-store", "X-Frame-Options: DENY",
                        "X-Content-Type-Options: nosniff", "Referrer-Policy: no-referrer", *headers]
                writer.write("\r\n".join(head).encode("latin-1") + b"\r\n\r\n" + body)
                await asyncio.wait_for(writer.drain(), 20)
        except (asyncio.TimeoutError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
            pass
        except Exception as e:
            self.cs.log(f"public page: internal error {type(e).__name__}: {e}")
        finally:
            self.open -= 1
            writer.close()

    async def answer(self, reader, writer):
        def reply(status, value):
            return status, ["Content-Type: application/json"], json.dumps(value).encode()

        lines = (await reader.readuntil(b"\r\n\r\n")).decode("latin-1").split("\r\n")
        first = lines[0].split(" ")
        if len(first) != 3 or first[0] not in ("GET", "POST"):
            return reply("400 Bad Request", {"error": "Not a request."})
        headers = {}
        for line in lines[1:]:
            name, _, value = line.partition(":")
            headers[name.strip().lower()] = value.strip()
        path = first[1].partition("?")[0]
        if first[0] == "GET" and path == "/":
            return "200 OK", PAGE, self.page
        if first[0] == "GET" and path == "/api/caravans":
            return reply("200 OK", self.state())
        if first[0] != "POST" or path != "/api/password":
            return reply("404 Not Found", {"error": "There is nothing here."})
        if headers.get("content-type", "").split(";")[0] != "application/json":      # other sites cannot make a browser send this
            return reply("403 Forbidden", {"error": "Not allowed."})
        size = headers.get("content-length", "")
        if not re.fullmatch(r"\d{1,6}", size) or int(size) > MAX_BODY:
            return reply("413 Content Too Large", {"error": "Too much."})
        try:
            m = json.loads(await reader.readexactly(int(size)))
        except (ValueError, RecursionError):
            m = None
        if not isinstance(m, dict) or not isinstance(m.get("id"), str) or not isinstance(m.get("password"), str) or not re.fullmatch("[ -~]{1,24}", m["password"]):
            return reply("400 Bad Request", {"error": "That password is not right."})
        host = (writer.get_extra_info("peername") or ("?",))[0]
        if host in LOCAL:                        # a web server in front of us says who is asking
            host = headers.get("x-forwarded-for", host).split(",")[-1].strip()
        host = self.cs.network(host)
        if self.server.banned(host):
            return reply("403 Forbidden", {"error": self.cs.BANNED})
        try:
            right = await self.server.right_password(m["id"], m["password"], host)
        except self.cs.Refused as e:
            return reply("400 Bad Request", {"error": str(e)})
        return reply("200 OK", {}) if right else reply("400 Bad Request", {"error": "That password is not right."})


async def start(server, cs, args):
    public = Public(server, cs, args.port)
    public.listener = await asyncio.start_server(public.serve, args.public_host or None, args.public_port, limit=16 * 1024)
    cs.log(f"public page: http://{args.public_host or '<this machine>'}:{args.public_port}/")
    return public
