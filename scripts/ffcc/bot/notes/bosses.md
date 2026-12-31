# Boss fights: mechanics for the play-testing bot

Read from the decompiled scripts and engine only. **Nothing here was tried in the running game.**
[C] = read directly in code or data. [G] = guessed or deduced.
Paths: `x.c:N` = `test-runs/uniq\x.c`; `scripts/x.c:N` = `...\test-runs\scripts\x.c`; `*.cpp` = `FFCC-Decomp/src\`.
Attack items and AI rows come from `param.cfd` (item table at 0x175f0, 72 bytes per row). Coordinates are (x, y, z). 25 frames = 1 s (PAL).

## 0. Things that hold for every boss

- [C] Recognise: monster script class `Monster_Logic`, `this.m18` = kind, `this.m1 == 11` = boss, `G599[0]` = boss, `G599[i]` = helpers. Engine: `Game.m_monObjects[]`, kind = `m_scriptHandle->m_baseDataIndex`.
- [C] **Can it be hit? `m_bgColMask` (CGObject + 0x1C0) bit 0x80000 set = yes** (gobject.cpp:1257-1262, charaobj.cpp:2090). 0x40000 = its attacks can hit. Mask 0x13 = locked, 0xC001F = normal. Use this instead of guessing from animations.
- [C] `sysControl(11,1)` switches ALL damage off during cut scenes (`m_flagBit5`, charaobj.cpp:1650). `sysControl(3,x)` = `CFlat.m_bossState` (cflat_runtime2.cpp:1845-1851).
- [C] `G811`: 0 intro, 1 fighting, 2 boss dead, 3 tree scene, 4-5 results (river_1.c:2908-3085). START (pad bit 4096) skips the intro and, at G811==3, the tree scene. last_* and meteo_* only use 0-2 (3 in meteo_2).
- [C] Boss hp 0 -> PRG 44: helpers hidden, control off, carried things dropped, G811 = 2 (river_1.c ~2770-2840).
- [C] After the tree (G811==4) each player must pick a prize: command 26 or 29 (scripts/river_1.c:7042-7062) sets `G1109[player]`; when all have done so `G1262 = 1` (12274) and the scene goes to `world` (`festa_0` after the last myrrh of the year). [G] = choose in the result menu and confirm with A, keep pressing until the scene changes.
- [C] Resistance 3 = immune, 2 = damage but no status (charaobj.cpp:1536-1615). No boss can be slowed or stopped.
- [C] Respawn numbers are seconds; 0 = never (monobj.cpp:1347-1351).
- [C] Phase rule for kinds with the default function: flag 1 = below 1/2 hp, flag 2 = below 2/3 and 1/3 (monobj.cpp:165, 3466-3491). Malboro, Armstrong, cave worm and Raem use 1/2; antlion uses 2/3 and 1/3; lizardman king has none.
- [C] Electric monsters (jellyfish 120, electric scorpion 125): plain hits shock the attacker; focus attacks and magic are safe (charaobj.cpp ~1810).
- Base hp: crab, orc king, malboro, Armstrong, golem, lizardman king 160; goblin king 80; gigas lord 120; Maggie 50; worm, iron giant, lich, Mio-Raem 200; antlion 250; dragon zombie 120; parasite 450; Raem 300. [C] multiplied by cycle and player count (gobjwork.cpp:2538-2549).

## river_1 - giant crab (91)
1. [C] Boss at (0,0,-40) (scripts/river_1.c:10579-10581). Always hittable except during its jump. Thunder immune.
2. [C] Phases below 2/3 and 1/3 hp (shell breaks). When hit: 10/20/30 % chance to jump (state 100) to the next corner (40,-40), (40,40), (-50,-40), (-50,40); not hittable from frame 33 until landing (monobj_boss.cpp:2420-2642). Follow it.
3. [C] Swipes hit at frames 6-11 and 18-19; slow bubbles; thundara; thunder pow 8 in the last phase from cycle 3.
4. [C] Helper reaver mu 94 at (40,-40), a second at (40,40) with 3-4 players, back after 60 s. [G] kill when near, otherwise ignore.
5. No trap, no switch. Ends with the general ending.

## gob_2 - goblin king (103)
1. [C] King at (-1.5,-6,-44.3) is **locked (mask 0x13) until both locks are filled** (gob_2.c:4076-4185, 2560-2621, 2711-2790; spawns scripts/gob_2.c:10873-10883).
2. [C] Step 1: kill goblins 104 at (-42.6,-26,80.5) and (42.9,-26,80.3) (plus 105 at (+-123.9,-23,81.5) from cycle 2 with 3+ players) -> bossState 1.
3. [C] Step 2: kill goblins 106 at (-142.6,-25.8,82.8) and (142.9,-25.8,82.8); each drops a key (class `CarryItem`, m0==12).
4. [C] Step 3: pick up a key, carry it to a `Lock` object at (-24.3,-25.7,58) or (27.7,-25.7,58) and put it down there. Any key fits. Lock `m2`: 0 empty, 1 filled; `G51[7]` bits 1 and 2.
5. [C] Gates at z 46.6 and 24 open after 85 frames each; then bossState 2 and the king becomes hittable.
6. [C] Way up: (+-20,-26,74) -> (-4,-6,17) -> (+-40,-6,-8) -> (80,2,-40) or (-81,2,-38) -> (+-50,14,-101) -> (-1,14,-142).
7. [C] King teleports (25 %, state 100, about 74 frames unhittable) between (-1.5,-6,-44), (-85,-6,41), (84,-6,43), (-1.6,13.7,-141) (monobj_boss.cpp:18-23). The last one needs the way up.
8. [C] Attacks: melee <25, slow (cycle 2+), poison, fira, thundara. Goblins respawn after 30 s. [G] ignore them once the king is loose unless they block.

## mine_3 - orc king (99)
1. [C] King at (0,0.3,-295.5) (scripts/mine_3.c:11116-11120), hittable from the start.
2. [C] Below 1/2 hp: stronger set.
3. [C] **Below 1/5 hp: stands still and charges 600 frames (24 s, state 100), then a blast over the whole room** (radius 1000, pow 6), which also kills his helpers (monobj_boss.cpp:2076-2215).
4. [C] After the blast he cannot be hit and dies by himself 300 frames later. The fight is won either way if a player survives.
5. Bot: burst him down inside the 24 s; at about 18 s stop, heal to full. [G] Whether a full-hp player survives pow 6 depends on defence.
6. [C] Swing <40 (frames 23-25), charge (18-26, step sideways), fire breath at 40-100.
7. [C] Helpers 100/101/102 respawn after 45 s: ignore, or kill when in the way.

## kinoko_1 - malboro (95)
1. [C] Stationary at (7.5,0.3,-78.3) (scripts/kinoko_1.c:10889-10899); always hittable.
2. [C] **Suction (state 100, up to frame 83) pulls players and a chalice standing on the floor from any distance**; only used at range over 100 (monobj_boss.cpp:1141-1205). Being within 100 avoids it.
3. [C] State 101: seeds fall at frames 0/5/10 on and around the target: keep moving.
4. [C] Within 100: poison breath, slow. Beyond: curse. Below 1/2 hp also ice pow 8 (cycle 3).
5. [G] Best place: beside or behind it, 30-60 away; carry Clear.
6. [C] Helpers: tiny worm 27, hell plant 96 (poison), magic plant 97, stone plant 98 (defence 16), back after 45-90 s. [G] kill only those near the boss.
7. No switch, no other trap.

## ruin_2 - Armstrong (107)
1. [C] At (152.5,-0.1,-241.7) (scripts/ruin_2.c:10902-10911). Thunder immune. No barrier: state 100 (unhittable) exists but no AI row uses it (monobj_boss.cpp:2216-2275).
2. [C] Sidesteps (states 102-104), so aim again before each blow.
3. [C] Stamp <30 (frames 24-28), slow, poison, two ranged ones; below 1/2 hp stop (cycle 2+) and curse 35 in front (cycle 3).
4. [C] Helpers: skeletons 109 and skeleton mages 108 around (252,-242), (152,-342), (203,-165), back after 45 s. Undead: Holy, or many hits.
5. [C] A key and `Lock` 3 also exist in this scene (ruin_2.c:129-145). Purpose unread. [G] not needed for the boss.

## gigas_8 - gigas lord (111) and Maggie (112)
1. [C] Lord at (0.4,0.3,-334) (scripts/gigas_8.c:10935). First hit on him -> about 360 frames of cut scene, damage and control off; Maggie enters through a side door (gigas_8.c:3537-3633).
2. [C] While Maggie has more than 1 hp the lord uses the set with item 1033 (heal, for monsters, any range); when she is out he uses stronger melee (monobj_boss.cpp:1267-1293). [G] He heals her and himself.
3. [C] Maggie cannot die: at 1 hp she turns unhittable and sits at (-172,3.4,-73) (charaobj.cpp:1476). Stop attacking her then.
4. [C] She casts slow and stop (cycle 2+) at range over 40-60. Takes full physical damage (resistance 0).
5. Order: [G] hit lord once, beat Maggie (50 hp), then the lord.
6. [C] Nobody respawns. Fight ends at the lord's hp 0.

## lava_2 - iron giant (121)
1. [C] At (0,-4.4,0). Thunder and Gravity immune. Hittable except when fetching a sword (state 102, about 230 frames, damage off) (monobj_boss.cpp:1324-1500; lava_2.c:3626-3745).
2. [C] **Number of swords = 1 + spare ones left.** Spares are taken away in lava_1: hit each of the 3 goblins carrying a sword (class `EventGob_a`) before it arrives (lava_1.c:2885-2965; `G51[6]` bits 1/2/4). Optional; it makes the boss weaker.
3. [C] A sword breaks after 5 or more of his own big swings (20 or more with the last one). Without swords he fights bare-handed for good.
4. [C] **State 100: goes to the edge opposite the target, then charges across the arena** (radius 130; moves from frame 16, hits frames 22-72, pow 5). Step sideways as soon as state 100 begins.
5. [C] Melee <80 (frames 23-38), shock wave, blast 60 ahead, rocks from cycle 2.
6. [C] Goblin mages 122 at (-92,54) and (75,44), back after 120 s: kill, they stay away long.
7. [C] Traps: 4 steam holes at (-76,120), (-135,13), (78,-116), (135,-29). A pot (`CarryItem` m0==13) put on one fires steam for 60 frames, 10 damage to anyone, giant included (lava_2.c:2068-2160). Optional.

## fort_1 - lizardman king (115)
1. [C] At (0,0,-120) (scripts/fort_1.c:11080-11085). Always hittable. **Fire immune.** No phases.
2. [C] Two floor switches: x 104..117, z 103..117 and x -106..-94, z -116..-103 (fort_1.c:4283-4470). Players, moogle and monsters press them; they release when left.
3. [C] While one is down a **saw** (kind 158, immune) runs round an ellipse of about 80 x 130: 10 damage and knock-back to whatever it touches, the king too.
4. [C] The king walks to a switch within 200 himself; he gives up if a player comes within 30 or the switch is already down (monobj_boss.cpp:1757-2020).
5. Bot: stay within 30 of the king, never stand on a switch, stay off the ellipse. [G] Using the saw against him is optional.
6. [C] Slam pow 5 <50 (frames 30-36), spin (22-46), ice and fire from 50-120 (cycle 2/3).
7. [C] Helpers: 2 coeurls 118 (240 s: kill), skirmisher 116 (90 s), wizard 117 (180 s, 3+ players only).

## cave_2 - cave worm (119)
1. [C] Stationary at (0,-10,-60) (scripts/cave_2.c:10632). **Ice immune.** Always hittable.
2. [C] **State 100 = suction until frame 108, bite at frames 51-126**, towards about (0, z 130) (monobj_boss.cpp:1612-1665). Always used if everyone is over 290 away, sometimes at 200-290; below 1/2 hp at any range.
3. Bot: fight within 200; on state 100 run away from (0,130). [G] Holding the stick away is enough.
4. [C] Body sweep <200 (frames 17-69), slow 200 ahead; below 1/2 hp blast pow 8, 120 ahead: stay at its side.
5. [C] Jellyfish 120 at (+-100,180), back after 45 s, **electric**: magic or focus attack only, or ignore.

## water_1 - golem (113)
1. [C] At (0,0,0) (scripts/water_1.c:10856-10868). Hittable the whole time.
2. [C] Below 1/2 hp it drops its armour (state 100) and gets faster; 75 % chance to put it back (state 101) (monobj_boss.cpp:2281-2418). [G] Just keep hitting.
3. [C] Punch (frames 12-25), ice of radius 200, fire, slow <40, fast projectile, spinning charge (cycle 2+, frames 30-80: step sideways).
4. [C] Water flans 114 (slow), back after 45-120 s. [G] Ignore unless touching.
5. No trap.

## desert_2 - antlion (123)
1. [C] Starts only when the chalice is past z < -4800 and **every player and the chalice** are below y 112 and more than 60 from (-262,120,-5268) (desert_2.c:3896-4180). [G] Carry the chalice down and wait there for all.
2. [C] Kill 3 scorpions 124 at y 111: (-187,-5090), (-407,-5170), (-341,-5020). The floor then sinks (120 frames later, players dragged to the middle).
3. [C] Kill 3 **electric** scorpions 125 at y 75: (-271,-5138), (-238,-5050), (-376,-5068): focus attacks or fire, no plain hits, no thunder.
4. [C] Kill 3 rock scorpions 126 at y 38, same places: defence 16, immune to magic except Gravity: focus attacks.
5. [C] Then antlion at (-300,-21,-5100), bossState 4 (desert_2.c:5638, 5812). Thunder immune. Stronger below 2/3 and 1/3 hp.
6. [C] Petrify breath radius 150, hits <90 pow 6 (frames 22-34), thunder in the last phase. Carry Clear; stay behind it [G].
7. [C] Scorpions near the boss return after 60 s (poison stings): ignore.

## swamp_3 - dragon zombie (131)
1. [C] Stationary at (3833,1.5,-4127) (scripts/swamp_3.c:10702-10705). Undead: Holy works; plain damage works too (resistance 2). Slow, stop, gravity, poison, curse, petrify do nothing.
2. [C] After its bite (state 100) the head stays down until state 101. [G] Best time to hit.
3. [C] Poison, petrify and pow 6 breath with the head up (monobj_boss.cpp:1666-1755). Carry Clear.
4. [C] 2 stone sahagins 132 at (3767,-4029), (3907,-4027): defence 16, petrify, back after 45 s. [G] Ignore or focus attacks.
5. [C] Trap: 4 floor plates (class `SinkQuad`, x 3753..3919, z -4060..-3989) sink with the number standing on them; 3+ (two of them) or 5+ (the others) players and monsters -> 1 hp per 60 frames, never below 1 (swamp_3.c:3343-3610). Harmless solo; online spread out.

## city_2 - lich (127)
1. [C] At (0,25.4,-137) (scripts/city_2.c:11213). **bossState bit 1 set = barrier, everything immune** (charaobj.cpp:1580-1600; city_2.c:3002-3152, 4497-4523).
2. [C] Class `SwitchSphere`: left m20==30200 at (-172.8,0.3,-38.6), right m20==30201 at (172.2,0.3,-38.6); m23 6145 = dark, 1 = lit.
3. [C] **A sphere lights when any spell hits it** (items 519-554, 560-565, 568, 569, 574: Fire, Cure, anything). Weapons do nothing.
4. [C] Left lit = barrier gone. Right lit = lich uses the stronger set, with Firaga, instant death (cycle 2+), and state 101 which puts out BOTH spheres (monobj_boss.cpp:1505-1605).
5. **Light only the left one.** [G, from code] With the right one dark he never puts them out. Still check bossState & 1 and relight.
6. [C] Fire, ice, thunder immune. Only weapons, Holy and Gravity hurt.
7. [C] Teleports between (0,25,-137), (0,0,-38), (-132,0,-38), (132,0,-38) (monobj_boss.cpp:25-30), about 108 frames unhittable. At the first point wait for the next teleport if the balcony cannot be reached [G].
8. [C] Skeletons 128, back after 90 s, undead.

## meteo_2 - meteor parasite (133-136), then meteo_3
1. [C] Target only kind **136** (core). 133/134/135 are immune to everything (scripts/meteo_2.c:11489-11512).
2. [C] The core is hittable only when open (0x80000). **It closes after 50 damage in one opening for 375 frames (15 s)**, then opens again (monobj_boss.cpp:1040-1105). Use the pause for helpers and healing.
3. [C] Below 2/3 and 1/3 hp: cut scene, damage off, the arena sinks (y 133 -> 90 -> 10). Holy and Gravity immune.
4. [C] Ducts 142-153 (hp 12) shoot poison in stage 0 and never return. [G] Kill the near ones.
5. [C] Tentacles, by element: 137 fire, 138 ice, 139 thunder, 140 poison. Back after 30 s (stage 0), 15 s (1), 90-180 s (2). [G] Ignore in stage 1, kill in stage 2.
6. [C] Beams: 134 pow 8 in stage 1; 135 in stage 2 at frames 25-50. Step sideways.
7. [C] Death -> `last_5` (meteo_2.c:4898), no player input seen.
8. [C] **meteo_3** (after last_4): same core with 1 hp. One blow at 136 ends it -> `ff44_2`, the ending (monobj_boss.cpp:1118-1123; meteo_3.c:3505-3761). [G] The player has control and must land that blow.

## last_5, last_0, last_1, last_2 - Mio and the memory questions
1. [C] last_5 at entry: needs 5 different questions from the diary (`G99`, `G355` entries); if not -> `last_6` -> `world` (last_5.c:5-13, last_6.c:2631). A fresh or hacked save therefore cannot finish the game this way.
2. [C] last_5: walk to z < -20 (scene), talk to Mio, talk again when `G2039`==2 -> `last_0` (last_5.c:2584-2605, 3503-3550).
3. [C] last_0: talk to Mio. Two yes/no menus (messages 171, 172): **choose option 0**; option 1 twice sends you back to `village_0` (last_0.c:5185-5240).
4. [C] Then questions with 3 answers (`dispCubeMes ... G2036`). **Right option = script global `G2037`** (0, 1, 2 from the top), also in `eventWork[160+i]` (last_0.c:5574-5690; scripts/last_0.c:8541-8960). G2037 in last_0, last_1 and last_2.
5. [C] Wrong answer: every player loses 1 memory (`csys[-0x1B6]`) and must kill 2 monsters (156/167/168/169, class `ZakoBattle`); then the quest goes on as if right. Never fatal by itself.
6. [C] Progress `eventWork[100]`: to 4 in last_0, 7 in last_1, 10 in last_2. Then talk to Mio (`G2041` 2 or 3) -> next scene; last_2 -> `last_3`.
7. [C] Mio stands at about (0,-20) in last_0, (0,-40) in last_1, (0,-56) in last_2 (x, z). Talk radius unread.
8. Text windows need A. [G] Press A about once a second whenever no menu is open; never while a menu shows.

## last_3 - Raem (155)
1. [C] Stationary at (0,50.3,-100); hittable; Holy, Gravity and all status immune (scripts/last_3.c:7766-7770). [G] Raised: melee may need the right spot; magic works.
2. [C] Helpers 156 at (88,-37) and 168 at (-72,-43), two more with 3+ players. No timer: **only when ALL are dead does he revive them** (1/3 chance per decision, state 100, frame 58) (monobj_boss.cpp:516-600). Leave one alive, or ignore them.
3. [C] <80: hit pow 4 (frames 25-35); 70-130: hit pow 4 (19-30); >130: fire, ice, thunder pow 3. Below 1/2 hp also a ranged attack, 120 ahead, at any distance.
4. [C] Death -> long scene -> `last_4` (last_3.c:5495).

## last_4 - Mio-Raem (154)
1. [C] At (0,0.3,-250). The scene starts when a player passes z < 80 (last_4.c, director PRG 11).
2. [C] **Normal form: damage does NOT lower hp; it fills a counter** (charaobj.cpp:1468-1472). At 100 it transforms (state 100, unhittable, body radius 90) (monobj_boss.cpp:475-486).
3. [C] **Only the transformed form loses hp.** It lasts 10 decisions (monobj_boss.cpp:290-304), then state 101 (unhittable) and the counter starts again. So save strong spells and focus attacks for it.
4. [C] Read `m_actionBranch`: 0 normal, 1 changing, 2 transformed, 3 changing back.
5. [C] Normal attacks pow 4-6: <100 melee-range blasts, fire 180 ahead, ice at range, stop (cycle 1 too). Transformed: pow 7 and pow 9 at any range. [G] Heal to full before the counter reaches 100.
6. [C] **Memory capsules** (CGItemObj, `m_worldParamA` 0xCB, state 0x24) appear near a player who has memories left (random, about every 12 s, one per player) (last_4.c:722, 1293).
7. [C] The **owner** must hit his own capsule with **Cure, Clear or Life** (types 101-103) -> it becomes a magicite, item 259 (itemobj.cpp:896-912, 436-475).
8. [C] Item 259 casts at once, without charging: 1/3 = immune to all for 900 frames; else one of items 560-562 (Firaga, Blizzaga, Thundaga) or 568 (Curaga) (partyobj.cpp:1040-1052, 2205-2228). Used up.
9. [C] State 102: from frame 75 to 200 he sucks in capsules within 45 degrees in front (memory lost). Cast before that. No more capsules at hp <= 50.
10. [C] Death -> scenes with text windows (press A) -> `meteo_3` (last_4.c:5038).
11. [C] All players dead in last_3/last_4 -> `GameOver` -> `ffcc_2` or `ffcc_7` (last_3.c:717-765).

## Open
- How far bosses standing high (goblin king's upper point, lich's balcony, Raem) are in reach of melee.
- ruin_2 Lock 3; Mio's exact talk distance; which text windows close by themselves.
