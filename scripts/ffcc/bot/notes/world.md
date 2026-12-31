# World map as data (PAL), for the play-testing bot

Read from the decompiled scripts only; nothing here was checked in a running game.
`w:N` = test-runs/scripts/world.c line N; other scripts are named; `src/` and `include/` = FFCC-Decomp.
[C] = read in the code, [G] = guess or inference. Buttons: LEFT=1 RIGHT=2 DOWN=4 UP=8 A=0x100 B=0x200 START=0x1000.

## 0. Globals and memory
- G61 node, G62 node before, G59 entrance argument for the next scene, G2014=1 ship mode. [C]
- `sysVal0` year, `timerA` drops this year (0..3), `eventWork[9]` drops since the start, `evtFlag[200+stage]` level won once, `chaliceElement` 1 fire 2 water 4 wind 8 earth 16 unknown, `eventHeader[0..3]` element each stream needs, `stageTable[stage]` 100 = myrrh there, `bossArtifactStage[stage]` level cycle. [C]
- CGameWork offsets (include/ffcc/game.h:71-85): year 0x08, drops 0x0C, bossArtifactStage[15] 0x28, stageTable[15] 0x64 (header calls it m_unkStageTable), chaliceElement 0x10B4, eventHeader 0x10B8, evtFlag (bytes) 0x10CC, eventWork (shorts) 0x11CC. [C]; that 0x64 is the script's `stageTable` follows by elimination (0x28 is used as the level rank, src/gobjwork.cpp:2529) [G, strong]. CGameWork = Game+8, Game PAL 0x8021EEC0 (online_map.cpp:37).
- Stages: 0 river 1 gob 2 mine 3 kinoko 4 ruin 5 gigas 6 lava 7 fort 8 cave 9 water 10 desert 11 swamp 12 city 13 meteo.

## 1+2. Nodes and edges
Table and buttons: `NODES` at the end; every node is a `case` of the switch on G61 in mainBasha, w:10142-12327 (first line per node in `src`). [C]
- Directions are HELD bits (`getPad`, w:10036), read only while standing; release once the cart moves. A and B are fresh presses (w:10037). Only pad 0 counts.
- Input counts only with the menu closed (world param 10 != 0, w:10038), G2012==0 and m27==0 (w:10139-10140).
- `at` is the stop position of the cart: places from initBasha (w:8174-8370), junctions from the line ends (w:7654-8066) or WM_approach. The cart may stop some units away on arrival (up to ~35): compare with a radius, or better read G61.
- G61 is set only after the drive ends, then WM_MoveEnd runs (e.g. w:10160-10162).
- Edge conditions [C]: the 4/7 branch needs evtFlag[1], set on entering the map in year >= 2 (w:7522-7526). Before that RIGHT/UP at 3 drives straight to 5, and leaving 5 goes to 3 (w:10261 ff, 10452-10455).
- Scene that depends on state [C]: 13/40 are port_0, but port_2 while eventWork[1]==5 (w:10690, 11523); 22 is castle_0, castle_1 when eventWork[30]==80 (w:11186). 12/18/19 are three gates of the same town weapon_0 (G59 0/1/2).
- Joined only by WALKING through a scene [C]: 5-10, 15-20, 25-30, 45-50 (stream_0), 56-60 (stream_1), 13-40 (port_0 ferry / port_2 dry river). Joined only by SHIP: 6, 13/40, lava_0, 80.
- Ship "nodes" 73-77, 82-86, 91-98 (w:12369-12700) sail by themselves, no buttons. [C] 73 port_1>lava, 74/75/76/77 lava>port west/east/port_1/thief, 82/83 thief>port_1 / back, 84 thief>lava, 85/86 thief>port west/east, 91/94 port west/east>lava, 92/95 >thief, 93/96 >port_1, 97/98 port_1>port west/east. Ship lies at eventWork[2]: 1 port west, 2 port east, 3 lava, 4 thief, 5 port_1.

### Ferry and ships: state eventWork[1]
Set at the new year (castle_0.c:1050-1097) [C]: year 2 -> 1, 3 -> 2, 4 -> 4, 5 -> 5, year >= 8 -> 6. Winning water_1 while it is 5 -> 6 (water_1.c:14412-14415). So the river stays dry in years 5-7 until Veo Lu Sluice is won.
| state | port_0 (Jegon) | port_1 (node 6) |
|---|---|---|
| 0 (y1) | nobody (port_0.c:389-410) | no ship |
| 1 (y2) | ferryman, "not ready to sail" (port_0.c:8277-8280) | - |
| 2 (y3) | other side 50 gil | - |
| 4 (y4) | other side 50, volcano (lava) 500 | - |
| 5 | port_2, no ship; river bed crossed on foot [G] | option 0 lava 500, 1 thief 300 |
| 6 | other side 50, volcano 500, desert (thief) 300, port_1 100 | 0 port west, 1 port east (100), 2 lava 500, 3 thief 300 |
- Talk to the ferryman (option menu, port_0.c:7665-7724; port_1.c:6647-6760), then a price question "Let's go / Forget it": option 0 (port_0.c:7734-7749). Last option of the first menu = nowhere. The first volcano request adds extra texts and one more question (7671-7702). [C]
- Price is per head and halved with both ship items, x4/5 with one (7727-7732). Everybody has to have the money and stand near, otherwise refused (7752-7826) [G for the exact test].
- port_0 also asks once for 50000 gil when eventWork[110] is 30/40 (7592-7655): answer option 1. [C]
- After Kilanda: menu for the return trip (lava_2.c:12225-12305): state 4/6: 0 port west, 1 port east, (6 also) 2 thief, 3 port_1; state 5: 0 thief, 1 port_1. [C]
- Which options the thief_0 ferryman has per state: texts read (east, west, volcano, port), code NOT read.

## 3. Entering a place
- Stand at the node, press A once: loads the scene at once. The preview comes by itself; no yes/no. (w:10146-10148; MJ_SWING w:5751-5759) [C]
- EXCEPTION, the element menu, once the level there has been won (evtFlag[200+stage]) [C]:
  - two elements (w:5788-5839): 0 first, 1 second, 2 Enter, 3 Nothing. Node 2 water/wind, 7 fire/earth, 23 wind/earth, 26 fire/water.
  - one element (w:5842-5886): 0 element, 1 Enter, 2 Nothing. Node 17 water, 16 fire, 43 wind, 81 earth.
  - Choosing an element changes the chalice right on the map (no need to enter the level). Cursor starts at 0, DOWN moves, A confirms [G].
- Refusals: only the wrong kind of controller (messages 331/332, w:5763-5784). A level without myrrh, or an already visited one, can be entered. Chalice full cannot happen on the map (third drop goes to the festival). Preview shows myrrh when stageTable[stage]==100. [C]
- Entering a stream with the wrong element is NOT refused; it only sets G63=1 (w:10428-10434). [C]
- The map opens in the caravan menu after a load; it must be closed before the cart listens (w:10039-10137). Which button closes it (src/wm_menu.cpp) not read; [G] B. On the map B opens it (w:12329-12366) [C].
- After a level you stand at its own node (river_1.c:13857, gob_2.c:14595). [C]

## 4. The year
- Third drop of the year -> festa_0; else back to the map (river_1.c:11665-11745). [C]
- incMana (river_1.c:2490-2525): timerA+1; every OTHER stage below 100 gets +25, at 100 its cycle +1; the emptied level = 0. So a level has myrrh again after 4 further drops elsewhere (and is harder). New game: all 100 (village_0.c:1662-1677). [C]
- festa_0: START skips it (festa_0.c:581-645) -> year+1, drops 0, node 0 -> stream_2 (story text; a held A ends it after 60 frames, stream_2.c:4570-4589) -> village_0. [C]
- Leaving village_0 with evtFlag[81] in years 2..7 -> farewell_1 (village_0.c:2847-2851) -> map. [C]
- farewell_0 (closing the map menu with a character on their first trip, w:10077-10105) -> map, same node. [C]
- New year turns the streams (section 6) and the ferry state (above).

## 5. Road meetings, letters
- Checked on ARRIVAL at 1,3,4,11,14,21,24,31,41,44,51,53,80,81 (w:7434-7464 -> encountKaido w:5987-7431). [C]
- Story meetings, certain when due (w:5987-6090), D = eventWork[9]: y1 very first junction kai_cas_7 (evw 23), D>=1 kai_bla_0; y2 D>=4 kai_bla_1, >=5 kai_sma_1; y3 >=7 kai_bla_2, >=8 kai_xxx_0; y4 >=10 kai_bla_3, >=11 kai_xxx_1; y5 >=13 kai_bla_4, >=14 kai_xxx_2; y6 >=16 kai_bla_5, >=17 kai_xxx_3; y>=7 >=18 kai_xxx_4 (needs item 381 and gil).
- Otherwise 19 % per arrival, while the number of meetings G358 < (D+1)*3; never the same twice running. [C]
- They return to the map at the same node (kai_wep_0.c:7587-7591). [C]
- Buttons: text windows. A skips the typing, then turns the page / confirms a choice (src/mesmenu.cpp:350-378) [C]. Some have choices, prices (sell/buy with +/-) or a player picked by name. Pressing A repeatedly always takes the highlighted answer; [G] that gets through all of them, but may give away items or gil. Nothing in the map code needs a certain answer.
- Letters do not interrupt travel; they come in the scene after a level (mail.c, execReplyLetter river_1.c:6402). Buttons not read.

## 6. Miasma streams
Needed element per year&3 (castle_0.c:441-476) [C]; it holds for the whole year, repeats every 4 years:
| year&3 | 1st 5/10 | 2nd 15/20 | 3rd 25/30 | 4th 45/50 |
|---|---|---|---|---|
| 1 (y1,5) | water | earth | wind | fire |
| 2 (y2,6) | fire | water | earth | wind |
| 3 (y3,7) | wind | fire | water | earth |
| 0 (y4,8) | earth | wind | fire | water |
- 16 (unknown) passes all four (w:10429). stream_1 (56/60) needs 16 (stream_1.c:177-184). New game starts with fire (src/game.cpp:1338). [C]
- In the scene [C]: G59=0 starts at z about +300..345, G59=1 at about -300..-336 (stream_0.c:3539-3569). Walk to the other end: exit 0 near x -25..74, z 369..425 -> 5/15/25/45; exit 1 near x 23..35, z -401..-416 -> 10/20/30/50 (stream_0.c:1881-2205). Wind pushes back at z 0..250 and -300..-100: keep the stick held. Wrong element: nobody gets past z 0..-100. Right one: stay within 60 of the chalice; solo without moogle carry it (slower, 1.25 vs 2.0). No time limit seen.
- Which screen direction is "forward" depends on the camera: steer by position, not by a fixed button.
- Hot spots: put the carried chalice down on one (cave_0.c:5846-5866 -> send_intHotSpot 7455-7514). Put down = B: with something carried, B runs command 5 (src/partyobj.cpp:916-929 and 1097 ff) [C]. Picking up: [G] also B. onTalk does nothing. The change stays until the next hot spot or map menu. The first use shows a message.
- Positions (x, z) [C]: river_0 water (-84.45,329.5), (-10.77,-600.78), wind (188.29,454.91) [10518-10520]; gob_0 earth (-387.05,-362.3) [10161]; gob_1 fire (467.38,-79.76) [9657]; mine_0 fire (-287.28,-189.51), (24.45,-618.78) [9804]; kinoko_0 water (-279.93,122.11), (446.9,473.79), (678.49,-107.6) [10528]; ruin_0 wind (193.6,17.57), earth (-119.23,80.8) [10540]; ruin_1 earth (-106.04,259.52) [9909]; gigas_1 water (-559.3,512.37) [7371]; gigas_5 fire (1092.71,-1025.52) [7661]; cave_1 wind (227.77,-225.78) [9062]; desert_0 earth (-1047.95,-1688.5), (464.07,-871.77), UNKNOWN (-695.62,-945.21) [10606-10608]; desert_1 earth (-42.26,-3707.0), (-546.92,-3872.18) [9085]. None in fort, lava, water, swamp, city, meteo.

### The unknown element (desert_0, entered from 81)
The hot spot at (-695.62,-945.21) opens when eventWork[40] reaches 5 (desert_0.c:7648-7663). Steps, each a spell on a spot (x, z), order fixed (desert_0.c:8262-8357, spots 10619-10624) [C]:
1. (-496.31,-2514.55) spell kind 4
2. (639.8,-2157.72) effect 550-553 or 563
3. (1073.73,-1575.34) kind 1
4. kind 0 on (-329.6,-2322.7), then (-261.89,-2267.65), then (-540.47,-2236.08); a wrong order starts these three again
5. effect 545-548 on the hot spot itself (7741-7752), then put the chalice down there.
- [G] kind 0 = fire, 1 = blizzard, 4 = life; 545-548 = Holy, 550-553/563 = Gravity. The kind table was not read: test which spell counts by watching eventWork[40].
- The story meetings (eventWork[22]) only put marks on the GBA map (7648, 7971); they are NOT a condition. The magic_0 / letter quest in eventWork[28] is not a condition either; it is a side story (swamp_2.c:8833 one monster). [C]

## 7. Order for a full run
Which levels can be reached in which year was computed with a small search over NODES + the stream table + ferry state (elements from the map menus, so those levels have to be won first; before that, use the hot spot inside). The order itself is [G].
- Y1: 2 River Belle, then WATER in the map menu at 2 -> 5/10 -> 17 Mushroom Forest, 16 Mine. Exactly these 3 are the easy set; 2nd stream (earth) is closed.
- Y2: 7 Goblin Wall, menu FIRE at 7 -> 5/10 -> menu WATER at 17 -> 15/20 -> 23 Tida, 26 Moschet Manor. (With EARTH from 23, 25/30 -> 33 Veo Lu is already possible.)
- Y3: menu WIND at 2 (level refilled) -> 5/10 -> ferry 13>40 (50 gil) -> 43 Selepation Cave, 46 fort_0; third drop: 2, 16 or 17. (4th stream needs earth: closed.)
- Y4: menu EARTH at 7 -> 5/10 -> ferry -> menu WIND at 43 -> ferry back -> 15/20 -> menu FIRE at 26 -> 25/30 -> 33 Veo Lu, 32 magic_0; refilled levels on the way. Kilanda (lava) by ferry from now on, 500 gil.
- Y5: menu WATER at 2; from 6 by ship to Kilanda (500) and to 80/81 Lynari (300). Or 5/10 -> menu FIRE at 16 -> over the dry river -> 45/50 -> 52 Conall Curach, 54 Rebena Te Ra. 2nd stream (earth) closed, so Veo Lu not reachable from the west.
- Y6: FIRE at 7 -> 5/10 -> WATER at 17 -> 15/20 -> EARTH at 23 -> 25/30 -> 33 Veo Lu: won now, the river and all ship routes return (state 6). WIND at 43 opens the 4th stream.
- Finale: unknown element in desert_0 -> ship back -> any stream (16 passes all) -> 50 -> 51 -> 53 -> 56 -> stream_1 -> 60 -> 61 -> 63 meteo_0. Do NOT change the element on the way.
- Money: about 1000 gil per head for the ship trips.

### What the finale needs
- meteo_2 won -> last_5 (meteo_2.c:13600). It asks 5 different diary questions; `intLastQuestions(0)==0` sends you to last_6 -> map instead (last_5.c:27-30). A good end goes last_0..last_4 -> meteo_3 -> ff44_2. [C]
- A question comes from a diary entry (G99[], count G355, max 256) whose id is one of 23-35, 52, 55, 56, 58, 61, 62, 64-69, 71, 73, 74, 76, 81, 82, 84-86, 92-97, 101, 102, 104-122 (last_5.c:8296-8518). Five different ids needed; the newest entry is never picked. [C]
- Ordinary play fills it: the FIRST win of each level 0..12 adds its own id 23-35 (cave_2.c:14660-14760, same in all boss scenes; repeats add 5-9 / 36-40, which do not count), and most road meetings add one (kai_bla_0..5 = 106..111; kai_wep_0.c:7537-7556). Hence 5-6 different levels are enough. A save edited to late years without diary fails. [C]
- meteo music script also calls it with 1 (ffcc_2.c:5639): that wants a memory sum >= 10 too (last_5.c:8520-8562), else last_6. When ffcc_2 case 14 runs was not read.

## Open
- Button that closes the caravan menu after a load; thief_0 ferryman; port_2 crossing; letters' buttons.
- Spell kinds for the unknown hot spot; how to have Holy and Gravity solo.
- Choices in the individual road scenes were not read one by one.

## NODES
`to` lists every button that works alone, OR-ed as alternatives: press ONE of the set bits. Diagonals of the two also work.
```python
L, R, D, U, A = 1, 2, 4, 8, 0x100
NODES = {
    0:  dict(at=(229.09, 474.06), scene='village_0', to={1: U}, src=10143),
    1:  dict(at=(137.02, 471.38), scene=None, to={3: L, 0: D, 2: R}, src=10165),
    2:  dict(at=(122.11, 449.19), scene='river_0', to={1: D}, src=10239),
    3:  dict(at=(-15.97, 452.09), scene=None, to={4: R|U, 1: D, 6: L}, src=10261),  # year 1: 4 is skipped, arrives at 5
    4:  dict(at=(-42.54, 348.72), scene=None, to={5: U, 3: D, 7: R}, src=10342),  # only a stop from year 2
    5:  dict(at=(-101.90, 341.50), scene='stream_0', to={4: R|D}, src=10418),  # entrance 0; year 1: arrives at 3; walk through -> 10
    6:  dict(at=(-26.91, 477.81), scene='port_1', to={3: R}, src=10460),
    7:  dict(at=(13.05, 213.17), scene='gob_0', to={4: D|L}, src=10482),
    10: dict(at=(-424.89, 258.27), scene='stream_0', to={11: U|L}, src=10504),  # entrance 1; walk through -> 5
    11: dict(at=(-487.62, 253.12), scene=None, to={12: U, 10: R|D, 17: L}, src=10540),
    12: dict(at=(-550.19, 190.70), scene='weapon_0', to={11: D, 14: R|U, 13: L}, src=10621),  # entrance 0
    13: dict(at=(-657.90, 239.05), scene='port_0', to={19: R}, src=10690),  # entrance 0; port_2 while eventWork[1]==5; cross -> 40
    14: dict(at=(-616.25, -65.80), scene=None, to={18: D, 16: R, 15: L}, src=10719),
    15: dict(at=(-702.31, -37.18), scene='stream_0', to={14: D|R}, src=10800),  # entrance 0; walk through -> 20
    16: dict(at=(-600.88, -92.52), scene='mine_0', to={14: L}, src=10836),
    17: dict(at=(-513.25, 308.16), scene='kinoko_0', to={11: R}, src=10858),
    18: dict(at=(-584.94, 59.22), scene='weapon_0', to={14: R|U, 11: D, 13: L}, src=10880),  # entrance 1
    19: dict(at=(-623.39, 165.62), scene='weapon_0', to={13: L, 11: D, 14: R}, src=10949),  # entrance 2
    20: dict(at=(-737.06, -368.03), scene='stream_0', to={21: U}, src=11018),  # entrance 1; walk through -> 15
    21: dict(at=(-751.12, -406.41), scene=None, to={22: U, 20: D, 23: R, 24: L}, src=11053),
    22: dict(at=(-732.81, -455.34), scene='castle_0', to={21: D}, src=11186),  # castle_1 when eventWork[30]==80
    23: dict(at=(-629.38, -586.94), scene='ruin_0', to={21: D|L}, src=11212),
    24: dict(at=(-793.94, -365.81), scene=None, to={26: D, 21: R, 25: L}, src=11234),
    25: dict(at=(-798.99, -356.72), scene='stream_0', to={24: R}, src=11308),  # entrance 0; walk through -> 30
    26: dict(at=(-817.12, -293.44), scene='gigas_0', to={24: U}, src=11347),
    30: dict(at=(-804.20, -254.90), scene='stream_0', to={31: L}, src=11369),  # entrance 1; walk through -> 25
    31: dict(at=(-782.75, -225.66), scene=None, to={33: D, 30: R, 32: L}, src=11404),
    32: dict(at=(-694.31, -190.64), scene='magic_0', to={31: R}, src=11479),
    33: dict(at=(-863.79, -84.25), scene='water_0', to={31: U}, src=11501),
    40: dict(at=(-680.77, 454.25), scene='port_0', to={41: L|D}, src=11523),  # entrance 1; port_2 while eventWork[1]==5; cross -> 13
    41: dict(at=(-668.31, 498.75), scene=None, to={42: U, 43: D, 40: R, 44: L}, src=11549),
    42: dict(at=(-731.12, 429.94), scene='farm_0', to={41: D}, src=11683),
    43: dict(at=(-566.90, 619.20), scene='cave_0', to={41: R|U}, src=11705),
    44: dict(at=(-720.50, 497.88), scene=None, to={46: U, 41: R, 45: D}, src=11727),  # LEFT only counts together with UP (46) or DOWN (45)
    45: dict(at=(-667.75, 566.50), scene='stream_0', to={44: R|U}, src=11804),  # entrance 0; walk through -> 50
    46: dict(at=(-744.75, 462.69), scene='fort_0', to={44: R|D}, src=11843),
    50: dict(at=(-557.19, 613.12), scene='stream_0', to={51: L}, src=11865),  # entrance 1; walk through -> 45
    51: dict(at=(-532.19, 620.00), scene=None, to={53: U, 50: R, 52: D|L}, src=11900),
    52: dict(at=(-443.06, 683.12), scene='swamp_0', to={51: U|R}, src=11974),
    53: dict(at=(-431.91, 526.25), scene=None, to={54: U, 51: R, 56: L}, src=11996),
    54: dict(at=(-443.81, 485.28), scene='city_0', to={53: D}, src=12077),
    56: dict(at=(-119.43, 421.87), scene='stream_1', to={53: D}, src=12099),  # entrance 0, needs element 16; walk through -> 60
    60: dict(at=(-11.58, 44.70), scene='stream_1', to={61: U|L}, src=12134),  # entrance 1; walk through -> 56
    61: dict(at=(63.58, 8.87), scene=None, to={63: U, 60: R|D, 62: L}, src=12164),
    62: dict(at=(179.51, 70.94), scene='magmell_0', to={61: R}, src=12239),
    63: dict(at=(33.93, -200.25), scene='meteo_0', to={61: D|L}, src=12261),
    80: dict(at=(832.31, -47.75), scene='thief_0', to={81: U|R}, src=12283),  # entrance 1; reached by ship only
    81: dict(at=(808.31, 48.53), scene='desert_0', to={80: D|L}, src=12306),
}
```
