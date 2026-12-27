# Caravan server

Keeps shared caravans for the FFCC PC port, so a group of friends can carry on the same journey without anyone's PC
staying on. It needs Python 3.8 or newer, nothing else, and no game files.

    python3 caravan_server.py --name "Moonbase"

Players then choose **Multiplayer > Online > Add a server** and type the machine's address (`play.example.org`, or
`play.example.org:27440` if you changed the port). Open **TCP port 27440** in the firewall or router.

| Option | Meaning |
| --- | --- |
| `--name` | the name players see |
| `--port`, `--host` | where to listen (27440, every address) |
| `--db` | the file that holds everything (`caravans.db`); copy it to make a backup |
| `--players`, `--caravans` | limits (128 at once, 200 stored; besides, one address gets 16 places and 10 new caravans an hour) |
| `--list` | show the stored caravans and stop |
| `--delete ID` | delete a caravan for good and stop |

To keep it running on a Linux machine with systemd, put this in `/etc/systemd/system/caravans.service` (adjust the paths and
the user), then run `systemctl enable --now caravans`:

    [Service]
    ExecStart=/usr/bin/python3 /srv/caravans/caravan_server.py --name Moonbase --db /srv/caravans/caravans.db
    User=caravans
    Restart=always

    [Install]
    WantedBy=multi-user.target

## What is stored where

- **Server:** each caravan's name, crest, password check, list of members, and the world's progress (last 10 versions kept).
- **Player's PC**, in `UserData/online`: the server list, characters with their items and letters, and progress that could
  not be sent yet. Characters can join any caravan on any server.

Progress goes to the server when the game is saved.

## Playing together

Several players can travel with one caravan at the same time. The first to set out **leads**: the world's progress is stored
from their game. Everybody's own character is saved on their own PC.

The server only passes on what the games tell it; it does not run the game itself. About twelve times a second each game sends
where its characters are and what they do, and hears about everyone else in the same area:

- `at`: the area and up to four characters (one per player on that PC). The answer, `seen`, lists the people there, and which
  game should look after monsters that two games claim.
- `tell`: something that happened (a hit, a fallen monster, helping a friend up), passed on as `told` to the travellers of the
  same caravan in the same area. Strangers see each other but never affect each other.
  At most 16 characters see each other in one place; when more come, they are split into groups. The members of a caravan
  always end up in the same group, and at most 16 can be out with one caravan.

In every area one game is the **host**, shown with a crown. That is the leader's game, unless a friend was there well before the
leader. When the host leaves or drops out, a friend who is there takes over at once, with the monsters, the loot and the story as
they are, and the new leader's game can store the world's progress. The host drives the caravan across the world map: the others
ride along, into towns, dungeons and meetings on the road.

A caravan has one chalice (and one moogle), one set of treasure and one boss: whoever touched a thing last decides where it is,
and what is opened, unlocked, broken or cast is told to the others. The host keeps the list of what lies on the ground: somebody
who arrives later sees it too, and when two players pick up the same thing, only the first keeps it. Leaving an area takes everybody along; whoever leads the way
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
