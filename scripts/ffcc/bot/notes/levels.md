# What each level demands between its first scene and the boss arena

Read from the decompiled scripts in `test-runs/scripts/<scene>.c` (numbers after a colon are lines there) and from the
collision files `disc/files/dvd/map/stgNNN/mapNNN.mid`. Nothing here was played or tested in the running game.

- **[S]** = read in the script. **[C]** = from my own flood fill over the collision mesh (6-unit squares, step up 12, drop 30,
  every closable wall group counted as closed, fewest closed groups to the goal). It sees no lifts, no moving parts drawn
  at the origin, and no monsters. **[G]** = guess. Positions are (x, y, z); two numbers are (x, z).
- `G51[i]` = stage variable i (script global 51+i). `Var n` = variable n of the object. `group n` = collision group,
  closed with mask 47/15/111, open with 0/12/44 (`setBgGroupMask`; players collide with bit 1).
- "Necessary" below means: the flood fill found no way round it [C]. An obstacle not called necessary is only listed.

## Rules valid everywhere
- **MapJump** (river_0:4681) [S]: fires only if the one who steps on it carries the chalice, or in single player if player 0
  steps on it while the moogle carries it. Chalice on the ground = nothing happens. Number = Var 0.
- **Exit 9** in the first scene of a level = back to the world map. Exception: gob_1, where 9 leads to the boss.
- **Keys** (river_0:7630-7735) [S]: any key fits any `Lock`. Lock: Var 1 = number, `G43[number]` (global 43+n) = key id + 100 when used.
- **SwitchSphere** [S]: Var 20 number, Var 22 hits left, Var 23 flag, Var 5 set when triggered. Flag: 1 = weapon blow or certain focus
  attacks; 16 = Fire; 32 = Blizzard; 64 = Thunder; 1024 = Cure or Life; 2048 = any magic; 32768 = desert riddle;
  4096 = shield first (city). Code e.g. fort_0:8097. Element of an item = table in param.cfd (519-522 Fire, 523-526 Blizzard,
  527-530 Thunder, 536 Cure, 544 Life).
- **Foot switches** (`myFootSwitchAnim`, `myFunsuiSw`) [S]: a player or the chalice lying on it presses it; the chalice does not while the
  moogle carries it. So one player can do a pair: chalice on one, self on the other.
- **Hot spots** (`HotSpot`, Var 14 = element) [S]: no level script asks for the chalice's element (17 scenes searched). Never needed inside
  a level. That it matters for the miasma streams on the world map is from memory only.
- **Ground**: every gate opens through `setBgGroupMask` after a G51 or G43 change, so the ground scan must be renewed then. `land.py`
  keys its cache by open Locks only.

## river (river_0 -> river_1 boss)
- Start near (-217, 680). Exit 0 (-128, -25, -730) -> river_1. Exit 9 (-217, 710) -> world.
- Exit 0 reached with no closed group on the way [C]. The gate models of the Locks sit at the origin in the mesh, so the Locks
  themselves are not proven unnecessary by this.
- Locks 0 (-229, 0, 214), 1 (40, 6, 49), 2 (-429, -1, -48) (:7892). Keys: kind 43 at (-202, 252) :10452, kind 43 at (12, 77) :10464,
  kind 16 at (-397, -65) :10497. All reachable from the start [C].
- Two double foot switches: 6 (-84, 591) + 7 (-84, 548) -> G51[3] (group 14); 8 (117, 532) + 9 (122, 592) -> G51[4] (group 13); down for 14 frames,
  then open for good (:11439-11618) [S]. Not necessary for exit 0 [C].

## gob (gob_0 -> gob_1 -> gob_2 boss)
- Start (-502, -61, 17). gob_0 exits: 0 (-380, -62, -283) -> gob_1 (461, -61, 1); 1 (-300, -15, -331) -> (643, -3, 72); 2 (-132, 98, -502) -> (870, 99, -3).
- gob_1: 0 (467, -60, 61), 1 (650, -2, 135), 2 (869, 44) lead back. **9 (560, -580) -> boss gob_2.**
- All 9 + 13 spheres have flag 1: one blow each, the barrier is gone for good after 45 frames (gob_0:7977, :10168; gob_1:7944, :9666).
- gob_0 exit 0 needs no switch, but it ends in a closed room of gob_1: two shut gates, a crevice nobody can step over [G]. The switches 24100 and 24101 stand on the floor above it.
- So exit 1: gob_0 sphere 24006 (-296, 60, -308) (group 27), then 24103 (425, 60, -307) and 24104 (520, 60, -281) (groups 54, 55).
  From exit 2 also 24107 (852, 150, -372), 24108 (743, 142, -371); gob_0 exit 2 itself was not reached by the fill.
- Lock 0 (531, 121, -537) is necessary, group 13 opens 60 frames after the key (:7244). Key: kind 159 at (610, 125, -471) :9625.
- gob_2 has its own Locks 1 (-24, 58), 2 (28, 58); keys from kind 106 at (+-143, 83) :10876.

## mine (mine_0 -> mine_1 -> mine_2 -> mine_3 boss)
- mine_0 start (0, 0, -46), exit 0 (508, -1294), exit 9 (3, 9) -> world.
- Three crates (`Woodbox` Var 0 = 7, 8, 9; groups 21, 22, 23; G51[2] bit n) at (211, -180), (390, -400), (510, -1235): **all three necessary** [C].
- Only the cart (`Truck`, start (0, -70)) breaks them: hit it from behind, facing along the rails; one blow rolls it about 208 units
  (Var 20 counts down from 64). Var 5 = 1000 while rolling. At a line's end it returns to (0, -70). (:10595-11223) [S]
- Points stand wrong at first: step on foot switch 0 (340, -205) -> G51[0] = 1, and 2 (480, -1106) -> G51[1] = 1. Switches 1 (340, -155) and
  3 (480, -1056) set them back to dead ends. 30 frames, no need to stay.
- Rails: (0,-90) (37,-180) (390,-180) (390,-1032) (425,-1080) (510,-1130) (510,-1386). One player is enough.
- mine_1: start (510, -1587). Lock 0 (509, 0, -2146) necessary (group 14, :9676) before exit 1 (526, -2180); key: kind 52 at (498, -1988) :9001. Exit 0 back.
- mine_2: exit 0 (660, -3694) -> boss, free way [C]. Exit 1 (538, -2152) back.

## kinoko (kinoko_0 -> kinoko_1 boss)
- Start (-129, 0, 275). Exit 0 (-120, -486) -> boss. Exit 9 (-126, 352) -> world.
- The start area and the exit area are not joined by ground: **a mushroom jump is necessary** [C]. Mushroom 4 (-322, -5, -67) throws by
  (+50, +28, -40); from about there to exit 0 the way is free [C, landing place approximate].
- `myKinokoJump`: Var 0 number, centre Vars 35-37, count Var 14, press Var 15 must reach Var 26 (20) (:11785-11850) [S].
- It starts when count == G463 + 1, where the carrier of the chalice counts twice and the moogle never. In single player:
  **take the chalice from the moogle, carry it yourself, stand still about 20 frames.**
- Others: 5 (9, 31, 104) throws (-35, -30, +80) back towards the start; 6 / 0 (368, -268), which of them works depends on G2033; 7 (677, 95).
- Barriers depend on `G18 & 112` (:11283-11319): 16 and 32 leave group 15 (way to mushroom 4) open; **64 closes 15 and opens 21, 22**. Which way
  leads on in that case is not known.

## ruin (ruin_0 -> ruin_1 -> ruin_2 boss)
- ruin_0: exit 0 (-158, -480), exit 9 (-4, 433) -> world. Lock 0 (-183, 3, -391) necessary (group 13). Keys: kind 26 at (-65, -327) :10473/:10519,
  kind 4 at (-304, -8) :10503.
- Lock 1 (-357, -2, -36), overgrown (sphere 2500, flag 16, Fire), is not necessary [C].
- ruin_1: exit 0 (-62, -485) -> boss, exit 1 (-176, 414) back. Lock 3 (-37, -1, -458) necessary (group 14). Key: kind 26/37 at (8, -404) :9892.
- **At least six plants stand on the way to key and exit** [C]: 25100 (-25, 252), 25105 (71, 195), 25109 (204, 144), 25110 (334, 60), 25112 (303, -44),
  25113 (151, -14). Flag 16 = Fire only.
- A plant opens 30 frames after a Fire hit and grows back: single player 48 frames open after Fire (519), 192 after 520-522. Strength Var 22 = 32
  (64 with more players); 519 takes 4, 520-522 take 16, 533/534/560 take 64. At 0 it is gone for good (:8038-8100). So 8 x Fire or 2 x Fira each,
  or cast and run through. A Fire magicite or ring is therefore required.
- Lock 2 (312, 0, 334) needs Fire too (2510); not necessary [C].

## gigas (hall gigas_0, rooms 1-7, gigas_8 boss)
- gigas_0 exit 0 (0, -748) -> gigas_4. Exit 1 (-255, z): z < -600 -> 3, < -450 -> 2 (start 0), < -250 -> 2 (start 1), else 1. Exit 2 (255, z) the same ->
  5, 6, 6, 7 (:3144). Exit 9 (0, 75) -> world.
- Leaving a room leads to **gigas_8 only when G51[0] == 1023**, otherwise back to the hall [S].
- Bits come from killing certain monsters (`G599` spawn order): gigas_2 [0] -> 2 (:8477); gigas_3 [0] 4, [1] 8 (:8398); gigas_4 [0] 16, [1] 32 (:8599);
  gigas_5 [0] 64 (:8342); gigas_6 [0] 128, [1] 256, [2] 1 (:8707); gigas_7 [0] 512 (:8339). gigas_1 gives none.
  So rooms 2-7 must each be visited and cleared.
- Doors are `raceSw` plates (Var 0 number, Var 14 == 2 done): stand on it; it works only while the sign shows the own tribe. Four signs of
  180 frames each with one player -> wait up to 720 frames, then 28 frames.
- Hall plates: 0 (-175, -75) room 1; 1 (-175, -312), 2 (-175, -512) room 2; 3 (-175, -663) room 3; 4 (0, -675) room 4; 6 (175, -663) room 5;
  7 (175, -512), 8 (175, -312) room 6; 9 (175, -75) room 7.
- Plates to get out: 1 (-420, 518); 2 (-545, -375), (-545, -575); 3 (-1015, -800); 4 (0, -1120); 5 (1013, -800); 6 (545, -575), (545, -375); 7 (420, 518).
- Room exits: 1 (-335, 520); 2 (-475, -570), (-475, -370); 3 (-948, -800); 4 (0, -1038); 5 (935, -798); 6 (452, -372), (452, -572); 7 (340, 522).

## lava (lava_0 -> lava_1 -> lava_2 boss)
- lava_0 start (96, 19, 245). No exit 9; the ferryman at the start offers the way back, so do not talk to him.
- Exits 0 (-301, -638), 1 (-20, -678), 2 (100, -699) -> lava_1. For 0 and 2 the first hole is necessary (group 13), for 1 both (13, 14) [C].
- `LavaHole` (Vars 20/21 = stage index/bit): A (-53, 135, -314) G51[0]|1, pot (kind 13) at (-70, -293); B (-41, 166, -501) |2, pot at (-58, -505).
  Carry the pot to the hole and press.
- **They also open by themselves after 7200 and 14400 frames** (:10188-10245) [S]; waiting is a fallback.
- lava_1: only the **middle hole (-60, 188, -968)**, |8, group 14, is necessary before exit 3 (-48, -1126), from any of the three starts [C].
  Pots at (-341, -852), (24, -689), (462, -774).
- Three goblins (`EventGob_a`, Var 0) walk and open the holes when within 30 units; hitting one makes it run at double speed (:10034).
  Waiting for them may be enough [G]. Exits 0, 1, 2 lead back.

## fort (fort_0 -> fort_1 boss)
- Start (99, 0, 341). Exit 0 (-110, 190), exit 9 (100, 425) -> world.
- **Both Locks necessary**: 0 (-145, 224) and 1 (-75, 222); group 13 opens when both are used, about 250 frames later (:10979) [S, C].
- Keys: two lizardmen, kind 189; places by dice G51[6] = 1..3 (:10165): {(427, 65), (325, -373)}, {(-103, -377), (-559, 139)}, {(427, 65), (-559, 139)}.
  All four places reachable without the bridge [C].
- Sphere 28000 (337, 0, -97), any magic (:8141) -> log bridge (G51[7], group 15); not necessary [C].
- 28001-28003 wake stone lizardmen: leave them alone. Stairs (`myStairFlip`, Var 18) become slides at three or more people.

## cave (cave_0 -> cave_1 -> cave_2 boss)
- cave_0 start (-39, 0, 153). **Exit 0 (653, -258) is free from the start** [C]. Exit 1 (-540, -897) and 2 (-41, 101, -847) need gates and lifts; skip them.
  Exit 9 (-41, 218) -> world.
- cave_1, from every start: **spheres 27102 (947, -304) and 27103 (938, -314)**, flag 1, both within **4 frames** with one player (with two or more
  also 27101 (978, -297)) -> G51[4]|8, groups 13, 14 open (:9788, :9761). Necessary for exit 0 (813, -5, -535) [S, C].
  They stand 13 units apart; one sweep or area attack must hit both. Focus attacks on the list count. Not tested whether an ordinary blow does.
- cave_0 pairs of the same sort (not necessary): 27002 (-296, -123) + 27003 (-306, -133) within 12 frames; 27005 (-400, -548) + 27006 (-410, -552) within 8.
- Lifts (`elevater` 1 (234, -118), 2 (219, -328), 3 (-289, -429)): start when Var 18 == G463 + 1, i.e. everybody on it and one of them
  with the chalice; 179 frames; then step off once (:12313). Not necessary.

## water (water_0 -> water_1 boss)
- Start (-599, -40, -722). Exit 0 (-611, -40, -188) -> boss. Exit 9 (424, -730) -> world.
- **Only Lock 3 (-552, -40, -231) is necessary** (groups 19, 60; :8113) [C].
- With eventWork[1] == 5, key 3 is carried by kind 10 at (-450, -72) :11091. Otherwise it lies at (-434.8, -45.5, -52.4) (:7960), in the basin
  of the fountain worked by foot switch 3 (-320, -187), reachable from the start [C]. That the water lifts the key into reach is a guess.
- Fountain switches (`myFunsuiSw` 0-3) work only while held: 59 frames down -> G51[n] = 1, released -> 0 (:12142). Put the chalice on the switch,
  then fetch the key. Miasma: the key is about 175 units from the switch, outside the circle [G].
- With eventWork[1] == 5 statue 29003 (-489, -41) must first get **Cure or Life** (flag 1024) for switch 3 to work; the other statues belong to the side rooms.
- Other keys at (-403, -505), (-320, 307), (-765, 309); Locks 0 (-57, -220), 1 (-340, 202), 2 (-749, 240): side rooms.

## desert (desert_0 -> desert_1 -> desert_2 boss)
- desert_0 start (-256, 2, -197). **Exit 2 (913, -1515) -> desert_1, free way** [C]. Exit 9 (-221, -105) -> world, close to the start.
- Whirlpools 0 (-437, -1087), 1 (-738, -1864), 3 (587, -615) pull within 40 units and throw onto separate small ledges in the same scene
  (22-67 squares [C]): keep 45 units away.
- desert_1 start (-242, 0, -2982); whirlpool (-233, -2922) right behind it leads back. Exit 1 (-536, 151, -4501) -> boss, free [C]. Exit 2 (-192, 148, -4550) also
  leads there but the fill did not reach it.
- Rocks 14100-14111 (desert_1:9089), 14000/14001: one blow, not necessary. Riddle 14010-14018 optional; wrong hits call a monster.

## swamp (swamp_0 -> swamp_1 -> swamp_2 -> swamp_3 boss)
- swamp_0 start (-107, 4, 960), exit 0 (-1016, 319), free [C]; exit 9 (-90, 1059) -> world.
- swamp_1 start (-1257, 4, -110), exit 1 (531, -1007); exit 0 back. swamp_2 start (1120, 5, -1144), exit 1 (2982, -3625) -> boss; exit 0 back.
- In swamp_1 and swamp_2 the fill had to cross group 50 ground, which does not carry players (mask 0x80000000, swamp_1:3452). The way over it
  should be the `SinkQuad` pieces [G], e.g. swamp_1 #0 about (-930, -850), swamp_2 #0 about (2849, -3340).
  A ground scan may show a hole there.
- SinkQuad: Var 15 = weight, Var 14 = depth; deeper than 20 costs 1 HP every 60 frames (:10405, :10463). Cross without stopping, one at a time.
- No Locks, no switches.

## city (city_0 <-> city_1, city_2 boss)
- city_0 start (-769, -2, 393). **Exit 0 (-770, 50, 15) -> boss**, behind a door (group 13) opened by foot switch 1 (-771, 100, 60) (G51[3], :11146).
  Exit 9 (-770, 458) -> world.
- Order that needs least [C]: key -> Lock 0 -> foot switches 4 + 5 -> exit 2 -> city_1 -> its exit 2 -> back in city_0 on the upper floor
  -> foot switch 1 -> down to exit 0. The riddles of city_1 are then not needed.
  1. Key from kind 73/72 at (-1458, -20, -141) :10324; Lock 0 (-1267, -20, -155).
  2. Foot switches 4 (-1162, -230) and 5 (-1282, -230), both at once, 30 frames -> G51[4]|60, group 14 (:11223). One player: chalice on one.
  3. Exit 2 (-750, 20, -435) -> city_1 (947, 20, 361). Walk to city_1 exit 2 (1309, 30, 444) -> city_0 (-570, 40, -371).
  4. Foot switch 1. For the way down to the door: switch 8 (-686, 20, -391) opens group 15 (G51[4]|192, :11242); reachable from there.
- Lock 1 (-472, 20, -154) and its key at (-673, 20, 185) (:7370): not necessary.
- city_1 riddles, only if wanted: shields need magic, then a blow: 30100 (499, 247) Blizzard, 30101 (498, 91) Fire, 30102 (779, -93) Thunder;
  30103 (638, -93) Blizzard + 30104 (701, -93) Fire within 60 frames; 30105 (667, -268) any magic. `myMonsterQuad` plates want a being with a status
  (:10826-11290). Lifts by foot switches around (1305..1347, -124..-168).

## meteo (meteo_0 -> meteo_1 -> meteo_2 boss)
- meteo_0 start (141, 372, -816). Exit 0 (-209, 505) -> meteo_1 (-538, -15, -411); exit 1 (204, 522) -> (440, 16, -431). Exit 9 (226, -854) -> world.
- Boulders: spheres 31000-31010, flag 1, **6 blows each** (Var 22), G51[6] bit n (:7633). Necessary [C]: 31001 (-162, 296, -576) and 31010 (-161, 178, -168),
  then 31008 (-299, 70, 158) for exit 0 or 31009 (391, 56, 248) for exit 1.
- meteo_1: exit 0 (-130, -61, 554) from the first start, exit 1 (51, -46, 578) from the second, both free [C], both to the boss. Exits 2, 3 lead back.
- **Crystals 31100-31109** (6 blows each, G51[5]): when the chalice comes near one, G51[6] is set and the circle gets message 104 and sysControl(10, 1);
  breaking a crystal undoes it (:7208-7225, :7448). That this means "the circle fails" is a guess. Keep the chalice away or break the crystal.

## last (meteo_2 -> last_5 -> last_0 -> 1 -> 2 -> 3 -> 4 -> meteo_3 final boss)
- No walkable exit. Progress by talking to Mio (class `Mio`, about (0, 0, 60)); talk works when G2041 == 1..3 (last_0:10126) or G2039 == 1..2 (last_5:9152).
- **last_5 needs memories**: `intLastQuestions` (last_5:20 ff.) wants at least **10 diary memories** in all and 5 usable questions, otherwise it loads last_6.
  last_6 is a dead end: it always runs scene 201 (:29, :188), a message, setNewGame and clearing of the caravan data in memory, then the world
  scene (:9299-9352). Whether the save on the card is touched was not read. **A shortened or freshly made caravan ends here.**
- last_0-2: `ZakoBattle`, two monsters at a time, G2039 = 1..4 -> G599[0,1]/[2,3]/[4,5]/[6,7] (last_0:9117); scene goes on 125 frames after both are dead.
- Questions are shown in message window 4. The right answer is **G2037**, compared with the chosen line (last_0:12090). Wrong: every player loses one
  memory (csys -0x1B6, raised by addDiary, last_0:974). Four right ones (eventWork[100] == 4) lead on, otherwise the scene repeats.
- Dying leads to meteo_1.

## Not known
- Whether the river Locks are necessary; mushrooms 7 and 8 and the kinoko way in the `G18 & 112 == 64` case; whether one ordinary blow hits both cave spheres;
  how the sinking ground looks in a ground scan.
