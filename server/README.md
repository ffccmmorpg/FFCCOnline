# Caravan server

The meeting place for caravans of the FFCC PC port: it lists the caravans that are being played, and connects the players
of each. The caravans themselves are kept on the players' own PCs. It needs Python 3.8 or newer, nothing else, and no game files.

    python3 caravan_server.py --name "Moonbase"

The game comes with two servers in its list, Australia and New York. They may be switched off at any time, so for anything you want to count on, run
your own. Caravans and characters move along by themselves: they are on the players' PCs.

Players then add a line with the machine's address to `servers.txt` in their game's folder (`Our server = play.example.org`, or
`play.example.org:27440` if you changed the port) and choose it under **Multiplayer > Online**. Open **TCP port 27440** in the firewall or router.

| Option | Meaning |
| --- | --- |
| `--name` | the name players see |
| `--port`, `--host` | where to listen (27440, every address) |
| `--players`, `--caravans` | limits (128 at once, 200 open caravans; besides, one address gets 16 places and may open 60 caravans an hour) |
| `--admin-port` | serve the admin's web page on this port (off by default; see below) |
| `--admin-host` | where that page listens (only on the machine itself) |
| `--public-port`, `--public-host` | the same for the page for everybody (off by default; see below) |
| `--data` | folder for the page's log, bans and login (systemd's state folder, otherwise `caravan-data`) |
| `--keep-days` | how long the log is kept (90 days) |

To keep it running on a Linux machine with systemd, put this in `/etc/systemd/system/caravans.service` (adjust the paths and
the user), then run `systemctl enable --now caravans`:

    [Service]
    ExecStart=/usr/bin/python3 /srv/caravans/caravan_server.py --name Moonbase
    User=caravans
    Restart=always

    [Install]
    WantedBy=multi-user.target

## The admin's web page

With `--admin-port 8092` the server has a web page (`admin_web.py` and `admin.html` must lie beside `caravan_server.py`; Python 3.9 or
newer). It shows how many players are online, the caravans with their players, places and log, everybody who is connected, and the
log of the whole server: who joins and leaves, sets out, enters an area, falls, completes a level or saves. It also counts logins, unique
players (characters), addresses and caravans per day, week, month and in all, and the most players at once. Players can be
disconnected there, and addresses banned: one (`203.0.113.7`), a range (`203.0.113.*`, `203.0.113.0/24`) or an IPv6 network, for a while
or for good. A ban applies to everybody at that address, and the game tells them.

The first start makes up a password and prints it (with systemd: `journalctl -u caravans | grep password`); change it on the page.
If it is lost, delete `admin.json` in the data folder and restart. The page is plain HTTP, so it listens on the machine itself
only. To reach it from elsewhere, put a web server with HTTPS in front, for example with Caddy:

    redir /caravans /caravans/
    handle_path /caravans/* {
        reverse_proxy 127.0.0.1:8092
    }

The service above then needs `--admin-port 8092` in `ExecStart` and a line `StateDirectory=caravans`.

### Several servers on one page

If you run more than one server, the admin's page of one can show them all, behind its one login. Put a file `servers.json` in the data
folder of each. On the server whose page you use, with a key that you make up (32 characters or more):

    {"key": "<the key>", "others": ["https://b.example.org/admin"]}

and on the others only `{"key": "<the same key>"}`. Whoever has the key can do there what the page can, except log in or change the password,
so make the file readable for the server alone, and let only the first server's address in:

    b.example.org {
        @first remote_ip 203.0.113.7
        handle /admin/* {
            handle @first {
                uri strip_prefix /admin
                reverse_proxy 127.0.0.1:8092
            }
            respond 404
        }
        handle {
            reverse_proxy 127.0.0.1:8094
        }
    }

Players, logs, statistics and bans stay apart: a ban on one server does not count on the others.

A game reports a completed level itself. Games from before that was added are only noticed when friends finish a level together.

## The page for everybody

With `--public-port 8094` the server has a second page (`public_web.py` and `public.html` beside `caravan_server.py`; Python 3.9 or
newer) with the open caravans and how many players are online: what the list in the game shows. It has no login, shows no
addresses and stores nothing. It is plain HTTP on the machine itself too; with Caddy, at the root of the address that players use
for the game:

    play.example.org {
        reverse_proxy 127.0.0.1:8094
    }

With `--public-others https://b.example.org` (several with commas between them) the page shows the caravans of those servers too, the one with
the shortest ping first. The visitor's browser asks them directly and measures the ping, so each of them needs HTTPS and has to name
the other pages in its own `--public-others`.

Instead of addresses it takes a list like the game's `servers.txt`: `--public-others @/opt/caravans/servers.txt`. The line with the server's own
`--name` is left out, and the page of every other one is expected at its address, with HTTPS. The file is read again when it has changed, so the same
file can be put on every server and a new server needs no restart of the others.

**Join** opens the game with a link, `ffcconline://join/<caravan>?s=<server>&p=<password>`; the setup registers these links, and with RecompLauncher the game does as well. The page
reserves no place: the game connects and joins as if the player had chosen the caravan in its list, and a character is chosen there.
A password is checked on the page (ten wrong ones from an address, here or in the game, lock it out for five minutes) and handed to
the game in the link. The link names the server by the page's own address, and the game only follows it to a server in its list. A game
that is running already takes the link over, unless somebody is playing: then it asks them to go back to the title first.

## Versions

There are two, both in `online_client.h`:

- `kVersion` is the game's own, and the release's. It goes up with every release and is shown at the title.
- `kServerVersion` is the version of the servers this game plays on, `VERSION` in `caravan_server.py`. It only goes up when it has to:
  when the server and the game talk differently, or when games from before could no longer travel together with these. Friends in one
  caravan may have different games, so that includes what games tell each other through the server.

So a release that only changes the game leaves the servers alone, and everybody can go on playing.

A server only lets in games made for its own version. The server list says "Outdated client" when the server is newer than that and
"Outdated server" when it is older, and such a server cannot be entered.

The server checks this itself, on every connection: the first message has to be `status` with the game's server version in `v`. With another
version or none, as in games up to 0.2.2, it names its own version and hangs up. Such a game cannot join, see the caravans or
stay in one.

**Never give a server a new version before a game for it is published**, or nobody can join. The order is: raise `VERSION`,
`kServerVersion` and `kVersion`, tag, publish the release, then update the server. This says whether it is time:

    python3 scripts/ffcc/check_release.py --deploy

It wants the latest published release to have the zip with the setup in it and a game for this server, and the server's files to be the ones of its
tag. The workflow does not build a release whose tag is not the game's version, or whose game is not made for the server beside it.

The game itself asks GitHub for the latest published release when the title appears, and shows "Update Available" there when that one is
newer. It sends nothing but the request, and downloads nothing: the button opens the release's page in the browser.

It also asks GitHub for `projects/ffcc/servers.txt` as it is on `main`, and shows our servers from there, so a server is added or taken away by
changing that file; no release is needed. Without an answer the last list stays (`UserData/online/our-servers.json`), or the one that came with the game.
Only the `ffcconline*.duckdns.org` lines of the player's `servers.txt` are replaced. A `servers.txt` without any of them stays as it is, and nothing is asked.

## What is stored where

- **Player's PC**, in `UserData/online`: the server list, characters with their items and letters, and a copy of every caravan
  this player has travelled with (`caravans`): name, crest, password check, options, members
  and the world's progress. Characters can join any caravan on any server.
- **Server:** no caravans on disk. With the admin's page it keeps the log (names, IP addresses and what happened), the statistics, the bans and a
  hash of the password; without it, nothing. It holds a caravan in memory while somebody is with it, and ten minutes longer.

Any member can open the caravan with their copy and play, alone too; it is in the list while somebody is with it. When the
host's game is saved, every traveller's PC gets the new version. Whoever was away gets it the next time they meet the caravan.

**The host's progress counts.** Whoever comes to the caravan first is its host, and everybody plays the version on that player's PC.
Nobody else can bring in another one. To play the version of a certain friend, let that friend be the first in the camp.

If a caravan was played separately on two PCs, whoever joins with a version that the host's does not continue is told so in the
camp. Their own becomes a backup in `caravans/backup` when they set out. To go back to it, close the game and copy that file over
`caravans/<the caravan's id>.json`.

## Playing together

Several players can travel with one caravan at the same time. The caravan's **host**, marked with a crown in the camp, sets out
first, and the others can follow at any time. The world's progress is stored from the host's game. Everybody's own character is
saved on their own PC only, also whenever the host saves.

When the host leaves or loses the connection, the next one becomes the host, with the progress as it is: a friend who is travelling,
or else whoever has been in the camp the longest. A host who only lost the connection is the host again on coming back, unless
friends are travelling by then.

The server only passes on what the games tell it; it does not run the game itself. About twelve times a second each game sends
where its characters are and what they do, and hears about everyone else in the same area:

- `at`: the area and up to four characters (one per player on that PC). The answer, `seen`, lists the people there, and which
  game should look after monsters that two games claim. It also says how many play on that PC and for how many the level was
  filled with monsters; `members` passes that on, so that whoever comes later places the same ones. In camp `w` lists
  the other players on that PC (name, tribe, gender, look) and `b` says which of them (1 to 3) is still choosing a character;
  `members` passes both on, so that everybody has a row of their own.
- On the world map `at` also has `m`: where the caravan stands, in which direction, whether on the ship, and its stop. Whoever is
  on the map hears `map`: the other caravans (`c`, the 24 nearest) with that place or the scene they are in, and how many play in
  each town and level (`h`).
- `tell`: something that happened (a hit, a fallen monster, helping a friend up), passed on as `told` to the travellers of the
  same caravan in the same area. Strangers see each other but never affect each other.
  At most 16 characters see each other in one place; when more come, they are split into groups. The members of a caravan
  always end up in the same group.

A caravan is for four players at a time, or for two or three if its host says so (`limit` in the copy). Everybody
counts: each player on a PC, somebody who is still choosing a character, and for 45 seconds a traveller whose connection
ended without leaving through the menu. The list and the camp show it as "3/4 players".

- `hold` (a caravan, with the answer to its password if it has one) keeps a place while a character is chosen, for ten minutes
  at most; without a caravan it gives the place back.
- `places` asks for so many places for one PC, before one more player there may join in camp or on the world map.
- `status`, with the server version the game is made for in `v`, is the first message of every connection; see "Versions".

Enemies are for everybody who travels with the caravan, four at most, as in the original with that many players: more of them,
with more health. Their health follows when somebody joins or leaves in the middle of a level, and wounds stay in proportion;
their number stays as it was when the level was entered.

At the end of a level the caravan chooses its prizes. All PCs show the same ones: up to four artifacts that somebody found, and
the boss's rewards, which depend on everybody's score. One of the caravan's options is the rule for that:

- **One each** (as in the original): each prize goes to one player. The best score chooses first, then the next, across all
  PCs. Somebody who does nothing for 40 seconds lets the others go first, and a friend who has gone is skipped.
- **Shared:** several players may choose the same prize, and nobody waits for another PC.

One PC, the host's, decides for all enemies and bosses, and every friend is somebody they can go for. What a player does (moving,
attacks, spells, menus, taking damage) happens on that player's own PC at once and is told to the others.

In every area one game decides for all, and its player has the crown there. That is the host's game, unless a friend was there well
before the host. When that player leaves or drops out, a friend who is there takes over at once, with the monsters, the loot and the
story as they are. The host drives the caravan across the world map: the others
ride along, into towns, dungeons and meetings on the road.

The caravan's **options** are part of its copy: `limit`, `prizes`, `loot`, `moogle` (0: he stays away), `circle` (the size of the chalice's circle,
in percent of the original, 100 to 200) and `pace` (the moogle's speed: 100 is standard, anything above is fast). Whoever creates the caravan chooses them, and the
host can change them later with `rules`, in camp and on the way. Everybody hears of it at once, and their copies follow. The limit
cannot go below the number of players who are there.

The moogle comes along on every PC where one plays alone, and all of them are the same moogle: the PC whose player touched the chalice
last leads him. He follows the host, or, when he is fast, keeps to the middle of all players on their feet. A PC with several players has no moogle of its own; there
the chalice is seen moving by itself while he carries it. A caravan that hides him carries the chalice itself, as in the original with several players.

A caravan has one chalice (and one moogle), one set of treasure and one boss: whoever touched a thing last decides where it is,
and what is opened, unlocked, broken or cast is told to the others. The host keeps the list of what lies on the ground: somebody
who arrives later sees it too, and when two players pick up the same thing, only the first keeps it. With `loot` set to 1 ("One each") every
PC keeps its own copy of what monsters and chests drop, and players on one PC share that. Artefacts, quest items (Worn Bandana, Shella
Mark, Kilanda Sulphur, Cactus Flower) and what a player puts down are always single things. Leaving an area takes everybody along; whoever leads the way
answers "World Map or back?".

In camp, "Join Your Friends" goes straight to the area the travellers are in and puts the newcomer beside them. When somebody
talks to a villager, friends nearby see the same words (everybody in a dungeon does); whoever started the talk answers. In story
scenes whoever was in the area first turns the pages. After a scene everybody waits until all friends are out of it, 20 seconds
at most.

A game that has been silent for 25 seconds is taken out, so that its friends' monsters do not stand still.

Each game decides for itself whether its own players hit or were hit, so there is no waiting for the server.

Passwords are never sent when joining: the game proves that it knows them. The connection itself is not encrypted, so use a
password you do not use elsewhere.

`python3 test_caravan_server.py` runs the tests.
