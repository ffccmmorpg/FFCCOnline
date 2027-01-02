# Final Fantasy Crystal Chronicles for PC

> [!WARNING]
> **This is a work in progress, and there are likely to be bugs.** See the [known issues](#known-issues), and please
> [report](../../issues) what you find, with the log if you can.

> [!NOTE]
> **Practically everything added in this fork was made with AI** (Anthropic's Claude): code, testing and this readme, directed and
> play-tested by a person. The projects it is built on are other people's work, see the [credits](#credits).

An unofficial fan project that runs the GameCube game natively on Windows, made for one to four players together, on one screen or online.
What sets it apart:

- **A world with other players in it.** Meet other caravans in towns, see their ghosts in levels and follow them on the world map.
- **No Game Boy Advances, not even emulated ones.** Everybody plays directly with a controller and has a full menu of their own.
- **Assets from the official remaster.** Sharper textures, seasonal levels and new character looks, from your own copy of the mobile version.
- **Online without the hassle.** Two public servers are ready to use, with no ports to open. Join a caravan from the game or
  [the web page](https://ffcconline.duckdns.org), even halfway through a level.
- **European, American and Japanese discs**, and players of all three can travel together.

**You need your own dumped disc.** Nothing from the game is in this repository or in the setup.

**[Join us on Discord](https://discord.gg/yWbjESdsf4)** to find other players, get help, report bugs and share ideas.

## Multiplayer

**On one screen:** one to four players, each with a controller (two can share the keyboard) and a full menu of their own, in a
quarter of the screen each as soon as several play, where the original needed a Game Boy Advance for everybody.

**Online:** make a caravan and travel with friends, with several players on each PC.

- **Towns are shared.** You meet the players of other caravans there, with their names, up to 16 characters at a time.
- **Ghosts in levels.** Other caravans in the same level appear see-through. You see them play, but nobody gets in anybody's way.
- **Your caravan stays together.** Fights, bosses, loot, puzzles, conversations and the journey across the world map are shared.
- **See who else is travelling.** The world map shows the other caravans on the road and beside the places they are in, and the
  preview of a town or level says how many players are there.
- **Drop in and out.** Join a level halfway, come back after a lost connection, and carry on when the host leaves.
- **No waiting for the network.** Everybody's own PC moves their characters and decides what hits them.
- **The caravan is yours.** Every member keeps a copy of its progress, so anybody can open it again. Whoever opens it is the host:
  everybody plays the host's progress, and when the host sets out, everybody in the camp goes along.

In the game, choose **Multiplayer**, then **Online**. Two servers are in the list from the start, **Australia** and **New York**, so you can play right away.
Pick the one that is nearest to all of you. They are run privately and for free, with no promise that they stay up. Your caravans and characters are on your own PCs, so nothing is
lost if one goes: [run your own server](server/README.md), or join a friend's, and carry on there. Like any server, it sees the
IP addresses of its players and keeps a log.

### Join from the web page

**[ffcconline.duckdns.org](https://ffcconline.duckdns.org)** shows the caravans that are open on both servers right now, the server with the
shortest ping to you first, and how many players are online. Press **Join** beside one, and the game starts and takes you to it.

- **You need the newest version of the game first.** Installing it is what teaches Windows to open these links.
  Your browser asks before it opens the game.
- **Locked caravans** ask for their password on the page.
- **Already in the game?** At the title or in the menus it takes the link over. If you are playing, it asks you to go back to the title first.
- You choose your character in the game, so no place is taken until then.

The page has no login and shows no addresses. If you run your own server, it can have
[the same page](server/README.md#the-page-for-everybody).

When there is a newer version, the title screen shows **Update Available**. Go up past New Game to reach it; it opens the download page in your browser.
Most updates leave the servers alone, so you can keep playing with friends who haven't updated. If the server list says
**Outdated client**, you need the newest setup from **Releases** to play there.

## Upgraded textures and new looks from the mobile version

If you own the Android remaster, give the setup its `.obb` file and the game uses what is better or new in there:

- **Sharper scenery**, most of all in River Belle Path. In many other levels the remaster kept the original size.
- **Sharper characters, monsters, menus and text.**
- **Seasons:** eight levels get the remaster's repainted look when your caravan returns in a later year, such as an autumn River Belle
  Path or a snowed-in Veo Lu Sluice.
- **New looks:** a fifth look for every people, and 35 characters to mimic. Ask a moogle that stamps cards in its nest, or press **Z** on
  the world map. The mimics are [earned](docs/ffcc.md#new-looks-and-mimics) by playing.

It is optional, and **F10 > Graphics > "Sharper textures"** switches the textures on and off. Everything is made on your PC from your own
file; nothing of it is included here.

## Setup

**What you need**

| File | Where it goes |
| --- | --- |
| Your **disc image** as `.iso` or `.gcm`: European (`GCCP01`), American (`GCCE01`) or Japanese (`GCCJGC`) | Anywhere. You pick it in the setup, and it is only read. |
| *Optional:* the **`.obb`** of your own copy of the Android remaster | Anywhere. Pick it in the setup for sharper and seasonal textures and new looks. |
| *Optional:* a **`servers.txt`** from a friend who runs a server | In the unpacked folder, beside the setup, before you start it. |

Simplest: put them all in the unpacked folder beside the setup, and it fills them in by itself.

RVZ, GCZ and CISO images have to be converted to ISO first (Dolphin can). Windows 10 or
11, 64-bit, on a processor with AVX2 (most since about 2015); about 6 GB of room while installing, about 1.5 GB afterwards (9 GB and 4.5 GB with the `.obb`).

**Install**

1. Download `FFCCOnline-<version>-Windows-x64.zip` from **Releases** and unpack it into a folder of its own, not into the game's. Start
   `FFCCOnline.exe` in there: that is the setup. If Windows says "Windows protected your PC", choose
   **More info**, then **Run anyway**: the setup is not signed. Smart App Control, if switched on, blocks it.
2. Pick your disc image, a folder for the game and, if you have it, the `.obb`. Press **Install**.
3. The setup builds the game on your PC from your disc, which takes from a minute to several minutes. It needs nothing else, not even the internet.

**Update** by unpacking the newer zip and choosing the same game folder in its setup; saves and settings stay, and you need neither the disc image nor
the `.obb` again (textures from v0.3.1 or older need it one last time). **To add the textures later**, do the same and pick the `.obb`. If something fails, `setup.log` in that folder says why.

The same zip works with [RecompLauncher](https://recomplauncher.com), which asks for your disc image, builds the game and brings updates
without the setup's window.

Send friends the zip, never your installed folder or texture packs: those are made from the game.

**First steps:** controllers are given out in the order they are connected, and players 1 and 2 can use the keyboard instead. **F1** shows
the controls, **F10** the settings, **Start** or **Y** opens your own menu. More in the [guide](docs/ffcc.md).

## Enhancements

**Multiplayer**
- Local play without handhelds and online caravans, as [described above](#multiplayer).

**Resolution**
- Widescreen: the cameras show more at the sides, in windows of any shape.
- 2x, 4x and more, with shadows and heat haze to match, and blurs that stay as soft as they were meant to be.
- Sharper and seasonal textures from the [mobile version](#upgraded-textures-and-new-looks-from-the-mobile-version).

**Framerate**
- High Framerates, up to 240 Hz. It replaces WiiCompiled's experimental interpolation: the game itself draws each extra picture, with
  characters, camera, effects and menus placed for that moment. The rules still run at the original 25 steps a second (30 with the American and Japanese versions).

**Optimisations**
- Scenery, fur and particles are drawn in few, large batches, unchanged shapes stay on the graphics card, and work nobody sees is skipped.
- Shaders are prepared when the game starts, and a general one fills in, so new effects do not cause stutter.

**Graphics fixes since the fork**
- Correct shadows on the ground, light on characters, and bumpy ground in Mushroom Forest.
- No more blur and double outlines inside the chalice's circle.
- Scenery that fades near the camera, and leaves without holes behind them, as on the GameCube.
- Colours of text, and flicker in light trails and effects.

**Quality of life**
- Openings are skipped together, the game waits for everybody after scenes, and joint spells with online friends need no timing.
- Enemies scale with the whole caravan, and it can choose how prizes are shared.
- The host can change the caravan's options at any time: the number of players, prizes, shared or individual loot, the moogle (off, standard or fast) and how
  wide the chalice's circle reaches. A standard moogle follows the host, a fast one keeps to the middle of the group.
- New looks and 35 mimics from the [mobile version](#upgraded-textures-and-new-looks-from-the-mobile-version).
- Characters are made on the game's own screen, with typing on the keyboard, and button hints follow your controller.
- Safer saves with daily backups.

## Known issues

- The moogles' minigames and the radar, which ran on the handhelds, are not there.
- Some effects are not drawn as on the GameCube yet.

Bug reports and pull requests are welcome, see [`CONTRIBUTING.md`](CONTRIBUTING.md).

## Build it yourself

Not needed to play. The [guide](docs/ffcc.md#build) has all the steps; the translator is built with
`dotnet build translator/Translator.sln -c Release`. The **Installer** workflow makes the setup on GitHub.

## Credits

This repository is a fork of **[Luis Cota's port](https://github.com/luiscota99/Wiicompiled)** of the game, which is built on
**[WiiCompiled](https://github.com/patchzyy/Wiicompiled)** by patchzyy and contributors. WiiCompiled's own readme, about Mario Kart
Wii, is kept in [`docs/wiicompiled.md`](docs/wiicompiled.md).

- **inkwreck** - making the WiiCompiled logo
- **[aurora](https://github.com/encounter/aurora)** - the GX rendering/windowing backend this
  project's whole graphics layer sits on. MIT licensed.
- **[Dawn](https://dawn.googlesource.com/dawn)** - Google's WebGPU implementation, powering
  aurora's Direct3D, Vulkan and OpenGL backends.
- **[Dolphin Emulator](https://github.com/dolphin-emu/dolphin)** - an invaluable reference for Wii
  hardware behavior during development, plus the source of the free DSP coefficient ROM and the
  unmodified default WiiConnect24 bootstrap tree bundled with the runtime.
- **[Retro Rewind](https://wiki.tockdom.com/wiki/Retro_Rewind)** by ZPL and team - the mod
  distribution this project supports.
- **[Wheel Wizard](https://github.com/TeamWheelWizard/WheelWizard)** - the mod manager this
  project integrates with as a launch backend.
- **[FFCC-Decomp](https://github.com/zcanann/FFCC-Decomp)** by zcanann and contributors - the
  decompilation of Final Fantasy Crystal Chronicles (CC0), the knowledge base for that game's
  menus and symbol map.
- Everyone in the static recompilation community.

Bundled components and their licences are in [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).

**AI:** practically all of this fork's own work was done by Anthropic's Claude (Claude Code), and checked against the running game and
the decompilation. The port it was forked from says that it was developed with Claude, too. No decompiled code is compiled into it.

## Licence

[GPL-3.0](LICENSE), like WiiCompiled: you may use, change and share it, with the source, under the same licence. It comes without any warranty.

Not affiliated with or endorsed by Square Enix, Nintendo or the projects credited above. Final Fantasy Crystal Chronicles is a trademark of
Square Enix; GameCube, Game Boy Advance and Mario Kart Wii are trademarks of Nintendo.
