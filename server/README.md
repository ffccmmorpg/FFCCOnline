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
| `--players`, `--caravans` | limits (32 at once, 200 stored) |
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

One player at a time travels with a caravan; the others see who it is. Progress goes to the server when the game is saved.

Passwords are never sent when joining: the game proves that it knows them. The connection itself is not encrypted, so use a
password you do not use elsewhere.

`python3 test_caravan_server.py` runs the tests.
