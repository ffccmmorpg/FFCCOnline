# Final Fantasy Crystal Chronicles (GameCube) on WiiCompiled

This fork teaches WiiCompiled's translator and runtime to run the GameCube releases of
Final Fantasy Crystal Chronicles (European, American and Japanese) natively on PC, for one to four players on one screen and online. The game's
multiplayer mode was made for a Game Boy Advance per player. Nothing of that is needed here: everybody plays with a
controller (or a share of the keyboard) and opens their own menu, in their own quarter of the screen when several play.

Nothing from the game ships with this repository. You need your own dumped disc; the translator reads the executable
inside your disc and the runtime reads your extracted disc files.

## Status

Working:

- Title, roster, character creation, towns, world map, dungeons, combat, saves.
- One to four players on one screen, each with their own menu (command list, items, equipment, artefacts, treasures, money,
  favourites, family, letters), shop and smith.
- Fusing spells in the command list works for a player on their own. With a second player around, on the same PC or online,
  fused spells come apart and spells are combined by casting them together.
- Joint spells with friends on other PCs need no timing. Whoever's target lies there first starts the spell; the others put
  theirs on top. It goes off when the starter lets go. The starter's spell and the ones on top decide what it becomes (Life then
  Fire: Slow; Fire then Life: Holy), and where a recipe has two versions, a friend letting go before the starter gives the one
  for casting one after the other (Fira or Firaga). Everybody taking part flares up in the look of the new spell whenever it
  changes. B backs out. Between players on one PC, with no friend around, the game's own timing counts.
- Caravans online, with several players on each PC. Friends are players like those on this PC: enemies choose among everybody,
  charging, target circles, spells, attacks and sounds are seen and heard by all, and each friend has a corner of the screen with
  face, name, hearts and chosen command. A player has the same
  colour on every PC. No controller here reaches a friend; everybody's own PC moves them, runs their menus and
  decides what hits them, without waiting for the host.
- A caravan is for up to four players at a time; whoever creates it can choose two or three. The list shows how many places
  are taken, and nobody can join a full one: friends who are still choosing a character and other players on the same PC count.
- Whoever comes to a caravan first is its host: everybody plays the host's progress, and only the host can set out first.
  Everybody in the camp then goes along by themselves; whoever comes later chooses "Join Your Friends". When the host leaves, a friend takes over.
- The other caravans of the server on the world map, as small see-through carts (a ship at sea) with their names. The preview of a
  town or level says how many players are there.
- New looks for the players from the Android remaster, see [below](#new-looks-and-mimics).
- Two extra players on one keyboard when only two gamepads are present.

Known limits:

- The game works out 25 steps a second in the European version and 30 in the others, as on hardware. High Framerates draws more.
- The moogles' minigames, which ran on the handhelds, are not there. Neither is the handhelds' radar.
- Some effects are not drawn as on the GameCube yet.

## Requirements

Only for building it yourself; players need no more than the setup and their disc image.

- .NET 8 SDK, CMake, Ninja and LLVM-MinGW, as in [WiiCompiled's own readme](wiicompiled.md#building-from-source), and Python.
- Your own disc image of Final Fantasy Crystal Chronicles as a plain .iso/.gcm: `GCCP01`, or see [below](#other-regions) for `GCCE01` and `GCCJGC`.
  `scripts/ffcc/extract_disc.py` extracts it into the folder layout the runtime reads (`sys/` and
  `files/`, the same as Dolphin's Extract Entire Disc) and puts the game executable inside it where the
  translator wants it (`projects/ffcc/main.dol`). Compressed images (RVZ, GCZ, CISO) must be converted to ISO first.

## Other regions

The setup takes the European (`GCCP01`), the American (`GCCE01`) and the Japanese disc (`GCCJGC`) and builds the game from the one
it gets, in that disc's language. Players of all three can be in the same caravan. This project's own menus are in English in each,
and names with Japanese letters are written in Latin ones for the other players.

The sources name places in the game's program by their address in the European version. To build another one by hand, make its
source tree first and follow [Build](#build) in there, with `-DFFCC_USA=1` or `-DFFCC_JAPAN=1` added to the C++ flags:

    python scripts/ffcc/region_tree.py usa <empty folder> --dol <main.dol of the American disc>

`projects/ffcc/regions/<region>/addresses.txt` has the address of everything in both versions (`make_table.py` there made it from the
decompilation's symbol lists), and what differs in more than its address is under `#if FFCC_USA` or `#if FFCC_JAPAN`.
A new hook whose place does not exist in another version stops this step with a message.

## The setup

Every release has one download, `FFCCOnline-<version>-Windows-x64.zip`. `FFCCOnline.exe` in it is the setup, for players and for
[launchers](#recomplauncher). Unpack it into a folder of its own: the finished game's program has the same name. (Build-Setup.ps1 calls
it `CrystalChroniclesPC-Setup.exe`.)

Opened directly, it asks for the disc image, a folder, optionally the `.obb` of the Android remaster, and the online
servers to put into the game. It then unpacks the disc, translates its program, compiles that and links it with this
project's own, already compiled code. It works in the chosen folder only, needs no administrator rights, no internet
connection and no other programs. If something fails, `setup.log` in the folder has the details.

Running a newer setup over an installed game updates it and keeps saves, settings and textures. It finds the folder by itself,
needs no disc image as long as the unpacked disc is there, and asks to close the game if it is running.

What the setup needs from your files stays in the game's folder: the unpacked disc in `game`, and the pictures of the `.obb` in
`remaster` (about 1.4 GB; its sound, movements and scripts are left out). An update makes the sharper textures again from there when
they would come out different, so neither file is asked for again. The folder can be copied or moved, also to another PC of yours;
these two folders alone are enough to build the rest anew. A game that got its textures before `remaster` existed needs
the `.obb` once more. To be rid of the textures for good, delete `remaster` and `UserData/texture_replacements`.

Without its window: `FFCCOnline.exe /quiet /iso <image> /to <folder> [/obb <file>] [/servers <file>] [/noshortcut] [/nolinks]`.

To pass it on with a server of your own, any of these does:

- change `projects/ffcc/servers.txt` in your copy of the repository; every setup built from it has that list;
- start the **Installer** workflow by hand and fill in the servers there, for that one setup;
- put a `servers.txt` beside `FFCCOnline.exe`, for instance into the zip. It wins over the list inside.

A list that has none of our servers in it is left alone; one that has gets our servers as they are today (see "Versions" in `server/README.md`).

### RecompLauncher

[RecompLauncher](https://github.com/elripalda/RecompLauncher) opens no setup windows. The zip therefore
also has [`recomplauncher.json`](../recomplauncher.json), which tells the launcher how to use the same program without one.

- `FFCCOnline.exe /prepare [/iso=<image>] [/obb=<file>] [/nolinks]` builds the game into `app` in the launcher's data folder (`RECOMPLAUNCHER_DATA`,
  or else `recompdata` beside the program). The launcher runs it after every new release. `built.txt` there says what the game
  was made from; when that is still the same, it ends at once. The unpacked disc and the pictures of the `.obb` stay, so both files are needed only once.
  With an `.obb` that cannot be right it stops at once with `wrong-input remaster`, and the launcher asks for another.
- `FFCCOnline.exe /play [/obb=<file>]` starts that game and ends with it. If an `.obb` is given but its pictures are not kept yet, it
  makes them and the textures first. One that failed is not tried again until another is chosen.
- With the launcher (`RECOMPLAUNCHER=1`) the game does not look for updates, and it registers the `ffcconline://` links each time
  it starts, as `/prepare` does when it has built it. They open the game that was built or played last, should there be several.

[Quiver](https://github.com/QuiverLauncher/quiver-launcher) reads the same file. It offers an input that is `optional`,
like the `.obb`, only when the game's entry in its catalog lists it (`portInput`: `remaster`), so not for a folder added by hand.

Building the setup (no disc needed; the .NET 8 SDK, and Python with numpy):

```
./Launcher/Prepare-PortableTools.ps1
./Launcher/Prepare-Dependencies.ps1
./installer/Build-Setup.ps1
python installer/make_zip.py dist/CrystalChroniclesPC-Setup.exe dist
```

`.github/workflows/installer.yml` does the same on GitHub. `scripts/ffcc/check_clean.py <disc folder>` compares everything that
would be published with your disc (`--history`: also all older versions, `--dir <folder>`: a finished kit).

## Build

1. Build the translator: `dotnet build translator/Translator.sln -c Release`.
2. Extract the disc. The `--dol` option drops the game executable inside the disc at the path the
   translator reads (its SHA-256 is checked against `projects/ffcc/recomp.yml`):

   ```
   python scripts/ffcc/extract_disc.py <game.iso> <disc folder> --dol projects/ffcc/main.dol
   ```

   The disc folder is what `[paths] dvd_root` points at in the configuration below.
3. Translate, generate the data initialiser and emit the build graph (the translator targets .NET 8;
   with only a newer runtime installed, set `DOTNET_ROLL_FORWARD=Major` first). Output goes to
   `generated/`, which is git-ignored:

   ```
   dotnet translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll translate-recursive 0x80003154 --project projects/ffcc/recomp.yml --threads 8 --output-metadata generated/base_translation_output.json --prune-stale
   dotnet translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll generate-data-init --project projects/ffcc/recomp.yml
   dotnet translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll emit-build-shards --project projects/ffcc/recomp.yml --out generated/build_shards
   ```

4. Configure and build the runtime with the FFCC project flag:

   ```
   cmake -G Ninja -S runtime -B build-ffcc -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=<llvm-mingw>/bin/clang.exe -DCMAKE_CXX_COMPILER=<llvm-mingw>/bin/clang++.exe -DCMAKE_RC_COMPILER=<llvm-mingw>/bin/llvm-windres.exe -DCMAKE_CXX_FLAGS=-DRECOMP_PROJECT_FFCC=1
   cmake --build build-ffcc --target WiiCompiled --parallel 8
   ```

   The resource compiler must be LLVM-MinGW's `llvm-windres` (the toolchain's default is not found by cmake).
   On Windows, cmake also needs the C++/WinRT headers of a Windows SDK
   (`-DMKW_CPPWINRT_INCLUDE_DIR="C:/Program Files (x86)/Windows Kits/10/Include/<version>/cppwinrt"`).
   Re-run the translate step whenever a native override is added or removed (a new hooked
   address changes the translation).

## Configuration

The runtime keeps its user data (config, saves, caches, logs) in `%LOCALAPPDATA%\WiiCompiled` unless an
empty file named `portable.txt` sits next to `FFCCOnline.exe`, in which case everything lives in a
`UserData` folder beside it. For a build tree, create the marker once:

```
type nul > build-ffcc\portable.txt
```

### Resolution

F10 > Resolution draws the game at 2x, 4x or another multiple of the original's detail; it can change during play and is
kept in `Config.toml` (`resolution_multiplier`). 2x suits a 1080p screen, 4x a 4K one. Shadows, reflections, heat haze and other
effects that reuse the picture follow it. The pictures the game blurs with stay small on purpose, so that a soft background or
a glow is as soft as it was meant to be.

### Widescreen

The picture fills the window, whatever its shape: the cameras show more to the left and the right, and nothing is stretched. Menus,
text and logos keep their shape in the middle; hearts, commands and names go to the corners of the screen, and backdrops and fades to its edges.
F10 > Graphics > "Widescreen" switches back to 4:3 (`widescreen` in `Config.toml`). The rules of the game stay those of a 4:3 screen: where the
camera goes and how far the party can walk apart. The code is `runtime/src/hle/ffcc/ffcc_wide.cpp` and `runtime/src/hle/gx/gx_transform.cpp`.

### High Framerates

The game works out 25 frames a second (30 in the American and Japanese versions) and counts everything in them: rules, enemies, scripts, hits. It still does. In between,
the port draws as many extra pictures as the screen shows (up to 240 Hz): each has characters posed and the camera, effects,
hair, scenery and menus placed for its own moment, and then the game's memory is put back as it was, so fights, saves and
online play come out the same. If there is no time for all of them it draws every second or third. F10 > Graphics > "High
Framerates" (`dynamic_framerate` under `[video]`) turns it off for the original rate; it can be switched during play.

### VSync

The screen changes pictures only between two refreshes, so nothing tears. The game never waits for the screen: it takes the newest
finished picture. F10 > Graphics > "VSync" (`vsync` under `[video]`) turns it off; with the Vulkan graphics API it is always on.

### Sharper textures (optional)

Owners of the Android version of the remaster can have its textures in the port: scenery of levels and towns, characters, monsters and
weapons, the pictures of the menus, and the letters of all text. River Belle Path and the characters gain the most; for much other scenery the remaster
kept the original size, and those textures are left alone. A pack is made on your own PC from your own files (Python with
numpy):

```
python scripts/ffcc/remaster_textures.py <the remaster's .obb> <disc folder> <folder with Config.toml>
```

The whole pack takes about 1.2 GB. `--area river-belle` (repeatable) limits it to some parts; `characters`, `menus`, `fonts` and `looks` are parts too.

Where each texture is in the remaster is known already: `scripts/ffcc/remaster/known` lists names and positions, nothing of the
pictures. It fits one version of the remaster and of the disc; with another one the tool stops and says what differs, so that
it can be reported. After a change to the areas or the search, `--learn` makes the lists again (several minutes for all
levels); the setup cannot be built with outdated ones.

The letters are drawn afresh from the remaster's two typefaces, at the size and place of the disc's, and keep the colours the
game gives them. Accented letters and a few signs are not in those typefaces; they stay the disc's own.

Eight levels also get the remaster's repainted look, such as an autumn River Belle Path or a snowed-in Veo Lu Sluice, for
when the caravan returns in a later year. The game chooses by itself: a level looks normal until its myrrh has grown back
for the first time, and has its other season from then on. Some monsters and bosses
get the remaster's other colours then as well. Only textures change, not sky or lighting. Pieces of ground
that the remaster dropped are the disc's own, recoloured to match; what it left unpainted stays as it is. `--no-seasons`
leaves these looks out.

After a restart, F10 > Graphics > "Sharper textures" switches between the pack and the disc's textures at any time. Without
a pack, or for a texture that is not in it, the game uses its own. Do not share packs: they are the game's artwork.

### New looks and mimics

The same `.obb` holds characters that the GameCube game does not have: a fifth look for each people, men and women, and 35 more to
mimic. The setup (or the tool above) makes them into `UserData/looks`. Everybody can mimic any of them, whatever their people.

- **Choosing one:** a moogle that stamps cards, in its nest, has "I want to mimic." among its answers, and "I'll stop mimicking now." for
  somebody who does. On the world map, Z opens the same page; online it is also the last row of the caravan's options.
- **The fifth looks** are there from the start. A mimic needs its memory crystal, and the page says how to get it:
  - 9 come with complete sets of mog stamps, and the moogle hands over the crystal;
  - 18 are loot from bosses in a level's third cycle or later: Goblin Wall, the Mine of Cathuriges, Mt. Kilanda, the Lynari Desert,
    Conall Curach and Rebena Te Ra. In the remaster they were in dungeons that only it has;
  - 8, which were sold separately, come with the end of the story.
- A crystal counts for everybody on that PC. Who wears what, and the crystals, are in `UserData/looks.json`; the game's own save stays as it is.
- Friends see it when they have these files too, and the usual look otherwise.

### First start, and moving the game to another PC

Without a disc folder the game looks for a `.iso`/`.gcm` of the disc it was built from beside `FFCCOnline.exe`, or asks for one, and
unpacks it into a `game` folder next to the program. The image is only read and can be moved away afterwards. No Python or
other tools are needed for this step; compressed images (RVZ, GCZ, CISO) have to be converted to ISO first (Dolphin can).

`python scripts/ffcc/package.py build-ffcc <empty folder>` puts the program, its libraries, `servers.txt` and `portable.txt`
together, without any disc files, settings or saves. The folder can be copied to another PC before or after the first start:
settings, characters and saves are in `UserData`, the unpacked disc in `game`. The program itself is translated from the
code on the disc, so a finished build is not free of the game's own work: whoever wants to stay clear of that builds it from
their own disc with the steps above.

`servers.txt` beside the program lists the online servers that come with it, one `name = address` per line. At first those are
Moonbase and New York, private servers without any promise that they stay up. Our own servers in it are brought up to date from GitHub at the title. The game never writes to the file. To play on another server, add a line for it there and
open the server list again; the game shows servers by name only. Servers added in the game up to v0.4.0 are still in the list (`UserData/online/servers.json`).

Caravans are kept in `UserData/online/caravans` on every member's PC, characters in `UserData/online/characters`. A server only
lists the caravans that are being played and connects their players. A caravan also has options. Its host changes them in camp (Y), on the
world map or with the menu open in a level (Z), and they count for everybody at once:

| Option | Choices |
| --- | --- |
| Players | 2, up to 3 or up to 4, those on one PC included |
| Prizes | **One each:** after a level you choose in turn, and each prize goes to one player. **Shared:** several may choose the same one |
| Loot | **Shared:** what monsters and chests drop goes to whoever is first. **One each:** every PC gets its own, except for artefacts and quest items, which go to whoever is first |
| Moogle | **Off:** one of you carries the chalice. **Standard:** he follows the host. **Fast:** he keeps up with the group and stops in its middle |
| Chalice's circle | Original, 125%, 150% or 200% |

How they work is in [the server's guide](../server/README.md#playing-together).

Then edit `build-ffcc/UserData/Config.toml` (created on first start, or write it yourself):

```toml
[paths]
dvd_root = "<disc folder from the extract step>"   # may be left out: the game folder beside the program
```

### Environment variables

All optional; the config file covers normal use.

| Variable | Effect |
| --- | --- |
| `WIICOMPILED_CHEATS=god,dmg8` | Test cheats (invulnerability, damage multiplier). |
| `WIICOMPILED_STALL_SECONDS=<n>` | Abort with a stack dump when the guest makes no progress for n seconds. |
| `WIICOMPILED_WATCH=0xADDR,...` | Log writes to guest addresses. |
| `WIICOMPILED_STATS=1`, `FFCC_DEBUG_LOGS=1` | Extra runtime statistics and debug logging. |
| `WIICOMPILED_AUDIO_DUMP`, `WIICOMPILED_AX_VOLWB` | Audio debugging. |
| `WIICOMPILED_HOME=<folder>` | Use `<folder>/UserData` and `<folder>/servers.txt` instead of those beside the program (several games at a time). |
| `WIICOMPILED_PAD_FILE`, `WIICOMPILED_SHOT_DIR`, `WIICOMPILED_NO_POPUP`, `WIICOMPILED_FAIL_FAST` | Automation: scripted pad input, frame captures, no dialogs, fail fast. |
| `WIICOMPILED_BOT=<name>`, `WIICOMPILED_SPEED=<1..8>`, `WIICOMPILED_BOT_PREPARED=<levels>` | For the [test bots](#test-bots): control through shared memory, a faster clock, practised characters. The last two only connect to a server on the same PC. |

### Test bots

`scripts/ffcc/bot` has bots that play a finished build through the controller, alone or as host and guests online, on a server of
their own on this PC. They write down events, pictures and alarms for whoever looks at the run afterwards:

```
python scripts/ffcc/bot/play.py <run name> --pcs 2 --start river_0
```

`--help` lists the rest. What is known about levels, bosses, the map and the smiths is in `scripts/ffcc/bot/notes`.

## Adapting the runtime to another game

Everything game-specific is either in the project manifest or behind the `RECOMP_PROJECT_FFCC` compile
flag:

- `projects/<game>/recomp.yml`: memory layout, DOL hash, entry points, hooks.
- `runtime/src/hle/project_guest_addresses.h`: the SDK globals and callbacks the HLE needs, one block per
  project. Add a `RECOMP_PROJECT_<GAME>` block with your game's addresses (from a symbol map or a
  decompilation) and select it with `-DCMAKE_CXX_FLAGS=-DRECOMP_PROJECT_<GAME>=1`.
- `runtime/src/hle/ffcc/`: FFCC-only modules (the players' menus, the online game, cheats); a new game gets its own
  directory. Game function addresses used by those modules live at the top of each file.
- Generic SDK changes made for the GameCube (OS, GX, audio, DVD, VI) are guarded by the project flag
  where they differ from the Wii behaviour, so the Mario Kart build is unchanged.

## Players and controls

Every connected controller can join; who plays is chosen on the game's own party screen.

**Which input drives which port.** Gamepads are assigned to ports in the order they are connected
(port 1 first). A port without a gamepad reads the keyboard through that port's own keyboard
bindings. Every binding is remappable: press **F10** in the game window, open **Controller settings**,
pick the port, and press the key you want for each button. Bindings are saved in
`UserData/keyboard_bindings.dat` next to the executable (portable layout) and survive updates.

Defaults when nothing has been remapped:

| Port | Move | A / B | X / Y | Start | Z | L / R |
| --- | --- | --- | --- | --- | --- | --- |
| 1 (no gamepad) | arrows = stick, WASD = cross | X / Z | C / V | Enter | Space | Q / E |
| 2 (`keyboard = 2` under `[players]`) | numpad 8 / 5 / 4 / 6 | numpad 1 / 2 | numpad 9 / 3 | numpad 0 | - | numpad 7 / minus |

IJKL is player 1's C-stick. Ports 3 and 4 have no keys. **F1** shows every player's controls in the game, and the
hints on screen follow the device each player last used. The menus use the d-pad or the left stick, A, B and L/R.

**Menus.** Start or Y opens a player's own menu and Start, or B on its first page, closes it. The only player on a PC gets all
of the screen, online too. With several, player 1 has the top left quarter, player 2 the top right, player 3 the bottom left
and player 4 the bottom right, and the strip at the bottom names the owner. That strip also says whether the game is paused
and, in a dungeon, shows the goal that earns extra points. Shops and the smith open in the same place. When friends begin a
scene while the only player here is in a menu, the menu moves to its corner until the scene is over.

**Pausing.** With everybody on one PC the game stands still while any menu is open. Online it stands still only while every
PC in the same place has at least one player in a menu; somebody who is still loading or has lost the connection is not
waited for.

**Skipping openings.** Start skips a level's opening, as in the original, but with company only once everybody has pressed it, on this
PC and on the others; the bottom of the screen counts, "1/4". Who leaves or has lost the connection is not waited for.
Online, the opening of a new game is skipped the same way.

**New characters** of a local caravan are made one player after the other, full screen.

**Several players on one PC, online.** In the caravan's camp players 2 to 4 press A on their own controller to come along, and
B to step back. The first time they make a character; later they return as the one they had, and A once more chooses another.
Their characters are kept with player 1's. The game's own creation screen is used, with
the character shown while looking through them, and letters can be typed on the keyboard. The camp gives everybody a row and shows
who is still getting ready; setting out meanwhile asks first. "Set Out" on the world map does not ask again who plays, but going
back to that page from the map still allows a change. "Bring a Friend" is closed online: characters are managed in the camp.

**Shaders** are built by each player's own game when it starts: in the background, about ten seconds the first time and half a
second after that. Until one is ready, or when a combination turns up that nobody has seen before, one general shader draws in
its place with the same result. It comes in 16 versions: the whole one, and leaner ones for draws with few stages, without
indirect textures or without an alpha test, of which the leanest that will do is taken. `WIICOMPILED_SHADERS=general` uses it for
everything, `WIICOMPILED_SHADERS=whole` only the whole version. "Stand-in shader while shaders compile" in the F10 menu turns it
off; the game then waits for each shader. The list of known combinations is `runtime/assets/pipeline/ffcc_pipeline_cache.db`;
what a game comes across beyond that is kept in its `UserData/Cache/pipeline_cache.db`.

**Dungeon starts.** Everybody presses A when they are ready and can open their menu before that. Dialogue choices addressed
to a player by name ("BBB, how do you reply?") are answered only by that player's controller; the others cannot move the
pointer. That is the original game's behaviour.

## Credits for this port

- **[WiiCompiled](https://github.com/patchzyy/Wiicompiled)** is the foundation: the static
  recompiler, the fiber scheduler, and the GameCube/Wii SDK reimplementation that everything here
  runs on.
- **[aurora](https://github.com/encounter/aurora)** by Luke Street renders the game's GX command
  stream.
- **[FFCC-Decomp](https://github.com/zcanann/FFCC-Decomp)** by zcanann and contributors (CC0): the
  decompilation of the PAL game was the knowledge base for the menus, the roster, the online game and the symbol map in
  `projects/ffcc/`.
- SDL, Dear ImGui, Dawn and LLVM-MinGW, through WiiCompiled and aurora.

AI assistance: the port was developed with Anthropic's Claude (Claude Code); every change was
verified against the game's behaviour or the decompilation.
