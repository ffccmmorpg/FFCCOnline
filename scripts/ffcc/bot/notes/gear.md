# Getting stronger the way a player does

[C] = read in code or disc table, [G] = guessed. Nothing here has been tried in the running game.
Scripts: `test-runs/scripts/<scene>.c`, engine: `FFCC-Decomp/src`. Items: table in `param.cfd` (disc, read only). Coordinates are (x, z).

## In short
1. River Belle always has the design **401 Novice's Weapon** and **412 Bronze Armour** in two fixed chests, and one creature always drops a Bronze. [C]
2. **Marr's Pass (weapon_0, node 12)** has both smiths every year, and in odd years (1, 3, ...) a merchant with materials and designs. [C]
3. First goal: 401 + Iron (500) + 100 gil = strength 15 -> 20. Second: Iron Armour 413 (150) + Iron (500) + 200 = 850 gil, defence 10 -> 17. Third: Warrior's Weapon 402, 1350 gil from nothing, strength 25.
4. The design is used up. A design whose result is for another tribe cannot be made.

## 1. Who and where
### Marr's Pass: weapon_0, map nodes 12 / 18 / 19 (three gates)
Year 1: reachable after the first stream with WATER (world.md). NPCs: weapon_0.c:330-345.

| Who | Class | At | Looks to | Stand near | Opens |
|---|---|---|---|---|---|
| Weapon smith | Blacksmith_0 | (128.1, -104.4) :8454 | (-x,+z) | (118, -94) | smithStart(8) :7254, all of 401-411 |
| Armour smith | Blacksmith_1 | (-235.8, -16.1) :9527 | +z | (-236, -4) | smithStart(12), see below |
| Merchant | Peddler_0 | (78.7, -7.8) :7819 | -z | (78, -20) | shopStart(8); only `year % 2 == 1` :340 |

- Positions, conditions and calls [C]; "stand near" is worked out from the rotation, whether the ground there is free is [G]. Peddler_1 stands at (83, -30): do not talk to that one by mistake.
- Armour smith makes 412-414, 424-427, 432, 434-437, 442-445, 451-454, 460 (mask :5744) [C].
- Everything at 100 % of the price [C].
- Merchant's list, row: item price (:5697-5714) [C]
  0 Bronze 300, 1 **Iron 500**, 2 Mythril 5000, 3 Bronze Shard 100, 4 Iron Shard 100, 5 **Alloy 250**, 6 **402 Warrior's Wpn 300**, 7 **413 Iron Armour 150**, 8 414 Mythril Armour 300, 9 427 Mythril Shield 250, 10 436 Iron Glvs 100, 11 437 Mythril Glvs 250, 12 444 Iron Sallet 100, 13 445 Mythril Sallet 250, 14 453 Iron Belt 100, 15 454 Mythril Belt 250.
- Entrances (:3097-3106) [C]: gate 0 (-46, 288), gate 1 (149, -287), gate 2 (-296, 32).
- Exits (quads :1649-1752) [C]: gate 0 about (-35, 364), gate 1 about (140, -363), gate 2 about (-413, -25). Walking in is enough; the chalice need not be carried (`G468 == 0`, :1902).
- The way between these points is not known; use the bot's path finding.

### Other places [C]
| Town | Node | From | What |
|---|---|---|---|
| Tipa village_0 | 0 | year 1 | only the parent of one's OWN family, by trade (below) |
| Alfitaria castle_0 | 22 | 2nd stream, year 2+ | smithStart(16) :6742 = 401-406, 412-423, 428-431, 433, 438-441, 446-450, 455-459; shopStart(20) :6748 the Marr's Pass list; shopStart(16) food |
| Fields of Fum farm_0 | 42 | ferry, year 3+ | shopStart(28) :7692 the Marr's Pass list; no smith |
| Shella magic_0 | 32 | 3rd stream, year 4+ | smithStart(32) :12206 accessories 461-491; designs 461-468 for sale |
| Leuda thief_0 | 80 | ship | shops 40-43 :7220-7274: designs 403-406, 414-417, 427, 437, 445, 454 and materials |
Shop NPC positions in castle_0 (-207,-40), (186,-174), (-57,96) :7249-7313; which is which was not matched. uma_1 also calls smithStart/shopStart (:5607-5610), when it is played was not read.

### Tipa, own family [C]
- FamilyNpc, onTalk village_0.c:8653. Only if the player's family is that NPC's and it is the father/first parent (`m1 == 1`).
- Trade 0 smith -> smithStart(0 + level), 1 tailor -> smithStart(4 + level), 6 merchant -> shopStart(0 + level) (:8683-8705, :11740-11850).
- Refuses in 77 % of talks while affection is <= 40 (:8668-8675): talk again. Price about 70 %, moved by affection (10..100).
- Level 0: smith 401, 402, 412, 413, 426, 435, 436, 452, 453; tailor 461-464; merchant food, Bronze 294, Iron 295, Alloy 307. Levels rise at the farewell with affection > 40 / > 80 (farewell_0.c:1453-1480).
- So a **blacksmith's or merchant's child is the best character for the bot**: smith (or cheap Iron) at home in year 1.
- Where it stands is drawn by lot on each visit: smith about (4,-41) or (72,-75); tailor (-152,-74) or (-139,-36); merchant (79,194) or (39,223), each shifted by 10 in one of four directions (:8385-8495). It may also walk about [G]. Use the object list, not a fixed point.
- A newly made character gets 200 gil (setCharaMakeEnd :2185, :2294; a merchant's child the same :2318) [C].

## 2. Talking
- Contact: distance below the sum of the radii (NPC 12 + player) and the player looks at the NPC within 45 degrees (gobject.cpp:840-876) [C]. Nobody needs to stand exactly in front: distance and the PLAYER's direction count.
- NPCs have worldParamA 200, so `me.target // 1000 == 200` = can be talked to [C]. Do not press before that.
- Button: partyobj.cpp command() gives talking to **B if CFlat.m_centerState == 0, otherwise A** [C]. Only towns call `setMapType(1, 49.8)` (weapon_0.c:12024, village_0.c:12174 ...), which matches the engine call that sets it (cflat_r2system.cpp:2089): so **A in towns** [G, strong]. If no window comes within about 1 s, try B once.
- After it: one or more text windows (A), then the menu opens **by itself: there is no choice window** (weapon_0.c:7210-7262) [C]. If somebody else is being served, only a text comes: try again later.

## 3. The shop menu (src/shopmenu.cpp, include/ffcc/shopmenu.h)
CShopMenu, size 0x158 [C]:
0x04 mode, 0x08 next mode, 0x0C timer, 0x10 subMode, 0x14 type (0 buy, 1 sell, 2 smith), 0x1C fade, 0x24 list top, 0x28 selected row, 0x2C visible rows (8), 0x3C yesNo (0 = yes), 0x44 quantity, 0x48 (u8) top choice, 0x4C number of rows, 0x50 table[64] (inventory slot of each design), 0x150 result item, 0x154 inventory slot of the result.

| mode | What | Buttons |
|---|---|---|
| 0, 2, 3, 5, 6, 8, 9, 11, 12, 14, 17 | fading (8 frames) or changing | press nothing |
| 1 | Buy 0 / Sell 1 / Leave 2 (0x48) | UP/DOWN wraps, A chooses, B leaves |
| 4 sub 0 | goods | UP/DOWN no wrap (0x28), A -> sub 1 if there is room and money, B back |
| 4 sub 1 | how many (0x44) | UP +1, DOWN -1, LEFT tens, RIGHT ones, A -> sub 2, B back |
| 4 sub 2 | sure? (0x3C) | UP/DOWN flips, A with 0 buys, B back |
| 7 | sell, the 64 inventory slots | A -> sub 2 -> A sells one for 25 % |
| 10 | smith: rows are the designs carried | UP/DOWN, A -> 13, only if this smith makes it; B leaves |
| 13 | make it? (0x3C) | A with 0 makes it, A with 1 or B back to 10 |
| 15 | takes money, design, materials; gives the result | nothing |
| 16 | put it on? (0x3C) | **A with 0 puts it on**, B or 1 does not; then back to 10 |

- In 13 the game sets yesNo to 1 and keeps it there if tribe, money or materials do not fit (SelectMake :1479). So: 0x3C == 0 in mode 13 = can be made. If it is 1: B, B.
- A smith opens at 9/10 directly, without mode 1. Without a design 8 empty rows are shown.
- Not sellable: worn things and all finished weapons, armour and accessories (items <= 158) (:627).
- Buy price = price * rate / 100; making = smithPrice * rate / 100. Rate is work+0xBE2.
- Closed again when work+0xBE0 is 0 and the player is free.

### Reading it from outside: a trap
The pointer is `MenuPcs + 0x878` (MenuPcs = 0x802EA1C0). The port swaps MenuPcs+0x82C..0x87B per player (`kOwn`, ffcc_menus.cpp:50-57). Outside the menu's own run the right value is only in `g_players[i].own`. **Do not read 0x802EAA38 directly**; add an accessor to FfccMenus that works out the place in `own` as `PictureLists` does (ffcc_menus.cpp:452). The same goes for 0x82C (equip state), 0x864 (page), 0x866 (phase): the present top level `page` field reads the shared address. The objects themselves can be read at any time.

### What the bot does wrong today
player.py presses B whenever `me["menu"]` is set. That closes every shop at once: check for shop / own gear task first.

## 4. Smithing
Row of an item (0x48 bytes): 0x06 value, 0x08 attribute, 0x20 price, 0x24 smithPrice, 0x26 materials[3], 0x2C counts[3], 0x38 results[4] (Clavat, Lilty, Yuke, Selkie; -1 none) [C].
Order of the tribes: `work+0x3E0 & 3` = 0 Clavat, 1 Lilty, 2 Yuke, 3 Selkie.
Rule (GetSmithItem singmenu.cpp:2185, ChkEquipPossible :2114) [C]: result = own tribe's column. If the own column is empty, another tribe's is shown but cannot be made.

Weapons (start 15), "price / making" [C]
| Design | Gil | Materials | Strength |
|---|---|---|---|
| **401 Novice's** | 100/100 | Iron | 20 |
| **402 Warrior's** | 300/300 | Iron, Alloy | 25 |
| 406 Master's | 500/700 | Mythril, Alloy | 30 |
| 403 Valiant | 500/500 | 3 Bronze, Cerberus Fang | 31 |
| 405 Victorious | 500/500 | 2 Iron, Ogre Fang | 31 |
| 404 Mighty | 500/500 | 2 Iron, Jagged Scythe | 32 |
| 407 Legendary | 1000/2500 | Orichalcum, Alloy, Ancient Potion | 33-35 |
408, 409 Lilty only; 410 Clavat only; 411 Selkie only.

Armour (start 10) [C]: 412 Bronze 80/100, Bronze -> 13; **413 Iron 150/200, Iron -> 17**; 414 Mythril 300/500, Mythril -> 22; 415-417 3 Iron + 2 special -> 24; 424 Diamond -> 27.

Tribe's own piece (start: Clavat shield 7, others 5) [C]
| Tribe | Bronze 60/80 | Iron 100/150 | Mythril 250/400 |
|---|---|---|---|
| Clavat | - | 426 -> 10 | 427 -> 15 |
| Lilty | 435 -> 8 | 436 -> 12 | 437 -> 15 |
| Yuke | 443 -> 8 | 444 -> 12 | 445 -> 15 |
| Selkie | 452 -> 8 | 453 -> 12 | 454 -> 15 |

Accessories give resistances or faster charging, no plain strength or defence. They can wait.
Strength and defence are the worn values + artifacts + base, at most 99 (CalcStatus gobjwork.cpp:1652-1841) [C].

## 5. Where designs, materials and money come from
Tables: `get_treasure(table, column)`; column = rand(4) in cycle 1, 2 + rand(4) in cycle 2, 4 + rand(4) later (river_0.c:11130) [C]. Below: cycle 1. "a / b / c / d" = one of the four, 25 % each. An opened chest is remembered (bits set river_0.c:8343) until one leaves the level for the map, which clears them (:4635-4637, and after everybody has fallen :6197-6199) [C]; so a level can be played again for its chests. The boss scene clears them as well (river_1.c:11727-11729 and two more places).

River Belle, river_0.c:10524-10530
- **(242.9, -480.0): 401 Novice's Weapon, always.**
- **(-320.9, -696.3): 412 Bronze Armour, always.**
- (170.7, 267.7): 452 or 426, half each. (142.0, -434.6): 435 or 443, half each.
- (94.9, 12.9): artifact 208 / 208 / 209 / 209 (defence +1). (14.7, 418.8): Cure. (-68.1, -367.6): Life.
- Creature 159 at (118, -363) carries a Bronze, always.
- Together: 412 + that Bronze + 100 gil = defence 13, with nothing bought.

Goblin Wall (not on the map in year 1), gob_0.c:10162-10167, gob_1.c:9658-9665
- gob_0 (-540.2, -302.8): 402 / 402 / 402 / 406. (-260.5, -163.8): 426 / 436 / 437 / 427. (-496.3, -186.2): Bronze / Bronze / Iron / 469. (-138.3, -366.3): - / - / 406 / 406. (-622.5, -448.4): strength artifact. (-579.6, -168.0): 228 heart, or 219.
- gob_1 (375.3, -424.3): 402 / 402 / 402 / 406. (539.0, -445.1): 413 / 413 / 413 / 414. (442.9, -423.7): 426 / 436 / 437 / 427. (639.8, -427.2): 444 / 453 / 445 / 454.
- Creatures 159 carry Bronze / Bronze / Iron / Iron: two in gob_0 at (-144,-270) and (-615,-353), two in gob_1 at (290,-112) and (610,-471).
- The best level for gear: 402 twice, 413 and about two Iron in one visit.

Mushroom Forest, kinoko_0.c:10531-10539
- (-333.3, -516.4): - / - / 426 / 436. (-474.3, -520.0): - / - / 444 / 453. (734.6, -23.1): strength artifact. (-300.3, -170.2): defence artifact. (395.6, -364.2): 219 or 228.
- Creatures: 7 at (-257,-183) an **Iron, always**; 78 at (-82,-417) Bronze or 401; 78 at (-168,-417) Bronze or 412; 78 at (277,-109) Bronze or 435; 81 at (-125,-276) Bronze / Bronze / 443 / 452; 19 at (106,30), (697,-59), (46,-138) Gold / Silver / Crystal Ball / -.

Mine
- mine_0 creatures 4 at (-286,-190) and (201,-781), mine_1 at (390,-1850): Bronze / Bronze Shard / Iron Shard / Iron. Chests (-174.5,-137.6) and three in mine_1: - / - / Alloy / Shiny Shard. mine_2 (780.7, -3489.1): 228 heart, always.

Money [C]: table 1 gives 20-28 gil a drop in river_0 (solo value; x number of players otherwise), 25-35 in kinoko_0. River Belle has about 5 such creatures solo, gob_1 about 11, so a visit is worth only 100-300 gil [G]. Selling gives 25 %: Gold and Silver from the forest, and spare designs and materials, are the other source. Never sell 401, 402, 413, 406, Iron, Alloy or Mythril.
With 200 gil at the start, the 600 for the first weapon takes a few levels; Iron from the forest saves 500 of it.

## 6. Prizes at the end of a level (game.cpp:1026, bonus_menu.cpp:320)
Points x 1.35 solo (1.25 / 1.1 / 1.0 for 2 / 3 / 4) against three marks gives tier 0-3; the offer comes from a tier picked by lot up to that one. Marks: river 127/160/200, Goblin Wall 148/185/232, mine 156/195/244, forest 145/181/227. What one already owns cannot be chosen. [C]

| Effect | Items and value [C] |
|---|---|
| Strength | 159-163, 175-178 = 1; 164-168, 179 = 2; 169-171, 180, 181 = 3; 172 = 4; 173, 174 = 5 |
| Magic | 182-185, 193-197 = 1; 186-188, 198, 199 = 3; 189, 190, 200, 201 = 5; 191, 202 = 7; 203 = 9; 192 = 10 |
| Defence | 207-210 = 1; 204, 211-213, 217, 218 = 2; 205, 214 = 3; 206, 215 = 4; 216 = 5 |
| One more heart | 228-231 (max HP +2 each) |
| One more command | 219-222 |
| Magic without a stone | rings 223 Fire, 224 Blizzard, 225 Thunder, 226 Cure, 227 Life |

Order for the bot (an opinion) [G]: 226 Cure / 227 Life ring > heart 228-231 > strength of 2 or more > defence of 2 or more > strength 1 > the first two extra commands > defence 1 > magic. A Yuke puts magic of 3 or more before strength.
Cycle 1 offers: river 159-161, 165 (S2), 182, 183, 193, 198 (M3), 208, 209, 219, Iron; Goblin Wall 161-163, 178, 187 (M3), 200 (M5), 210, 212 (D2), 219, 228; mine 159-161, 166 (S2), 188 (M3), 208, 209, 211 (D2), 219, 228; forest the same with 164 (S2) and 186 (M3). Levels won before offer Mythril, Orichalcum and 407 later.

## 7. Equipment menu (src/menu_equip.cpp)
- Y opens the menu in towns and levels, standing, free, HP > 0 (MayOpen, ffcc_menus.cpp) [C]. It opens on the page used last.
- Page = MenuPcs+0x864: 0 commands, 1 items, **2 equipment**, 3 artifacts, 4 temporary artifacts, 5 money, 6 favourites, 7 compatibility, 8 letters, 9 list. R next, L back. B or Y closes. Only press while phase 0x866 is 1.
- State (pointer MenuPcs+0x82C): 0x26 row (0 weapon, 1 armour, 2 tribe's piece, 3 accessory; UP/DOWN wraps), 0x28 row in the list window (0-7), 0x30 (0 rows, 1 list), 0x34 scroll.
- A on a row opens the list. It holds **all** items 1-158 carried in slot order, not only those that fit; the first entry is "take off" (accessories only). Position = scroll + 0x28. A puts on what fits and is not worn yet; then back to the rows. B back.
- List position of slot s = 1 + number of slots before s holding an item 1..158 (list also at 0x96800000 + player * 0x2800: shorts, [0] = count + 1, then slots).
- The list opens only if the player is free, carries nothing and (single mode) an item object is free (partyobj.cpp:2919, itemobj.cpp:544) [C].
- Worn: work+0xAC, 4 shorts = SLOT number in work+0xB6 (64 shorts), -1 none [C].
- Usually not needed: smith mode 16 puts it on. Only for things not put on there.

## 8. Plan, button by button
Before: play River Belle (chests 401 and 412, Bronze), then the forest if it is open (Iron). Set out when one of these holds, including money for the making:
- 401 and Iron and 100 gil; or 401 and 600 gil; or 412 and Bronze and 100 gil; or 850 gil (413); or 1350 gil (402). Buying needs an odd year.
Steps:
1. Drive to node 12 and press A to enter. Wait until the player is free.
2. If something must be bought: walk to (78, -20), turn to the merchant, wait for `target // 1000 == 200`, press A. A through the texts until shop.mode == 1.
3. Top choice 0, A. Wait for mode 4 sub 0. DOWN until row 0x28 is the wanted one (Iron 1, Alloy 5, 402 at 6, 413 at 7). Better: look the item up in shopList instead of a fixed row.
4. A (sub 1, quantity 1), A (sub 2, yesNo 0), A. Check that gil fell and the bag has it. Next thing, or B (mode 1), B (leave).
5. Weapon: walk to (118, -94), look at the smith. Armour and tribe's piece: (-236, -4). A, texts, wait for mode 10.
6. DOWN until table[selected row] is the slot of the design. A. Wait for mode 13. If yesNo stays 0 after about 10 frames: A. Otherwise B, B and note why.
7. Mode 16: yesNo 0, A (puts it on). Mode 10 again: next design, or B.
8. Check: `might` or `guard` rose and `gear` changed. If not worn: Y, page 2, row, list, A (section 7).
9. Walk to the exit of gate 0 at (-35, 364). On the map: save.
Guards: one button at a time, then wait until the mode or row has changed (8 frames of fading). Give up after 60 s with B until the shop is closed. Never buy twice because a press was not seen: compare gil.

## 9. What online_bot.cpp should add
Per player (work = the CCaravanWork):
- `gear`: 4 shorts at 0xAC. `slots`: all 64 shorts at 0xB6 **with** the empty ones (`bag` drops them, so slot numbers are lost).
- `artifacts`: 96 shorts at 0x136, to skip prizes already owned. `tribe`: 0x3E0 & 3.
- `request` 0xBE0 (1 shop, 2 smith), `rate` 0xBE2, `goods` count 0xBE4 and shorts from 0xBE6, `makes` 4 words at 0xC08 (bit item - 401).
- `shop`, by a new FfccMenus accessor: {mode, sub, type, top, row, yes, quantity, choice, count, table, item, slot}.
- `equip`, by the same: {page, phase, row, list, mode, scroll}.
Once, in the item book: price 0x20, smithPrice 0x24, materials 0x26 x3, counts 0x2C x3, results 0x38 x4.
Always: the year (also in towns), and CFlat.m_centerState (0x12AC in the runtime object), which settles A or B.

## 10. Not known
- Talk button A in towns: strong guess. Free ground at the three places to stand. How the paths run in weapon_0.
- How much money a level really gives; whether all creatures with a table drop it every time.
- Whether the shops keep the game standing still online while friends are walking about.
- Which castle_0 NPC is which; when uma_1 is played.
