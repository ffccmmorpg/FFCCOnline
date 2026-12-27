// The players' own menus on the shared screen, one quarter each, in place of the Game Boy Advances.
//
// The game has a complete menu for a single player: commands, items, equipment, artifacts, money, letters, shops.
// It is written for player 1 only. Here it runs once for every player who has it open: before each run that player's
// character, controller and menu state are put where the game expects player 1's, and afterwards everything is put back.
#pragma once
#include <cstdint>

struct CpuContext;

namespace FfccMenus {

void Frame(CpuContext* ctx, bool friendsInMenus, bool alone);  // once per game frame, right after the controllers were read
void RestorePads();                                            // before the controllers are read
void Draw(CpuContext* ctx);                                    // after the game's own menus
void CloseAll(CpuContext* ctx);                                // the scene goes away
bool Open(uint32_t player);
bool AnyOpen();
bool Paused();                                                 // the game stands still because of the menus

struct Rgb { uint8_t r, g, b; };
Rgb PlayerColor(uint32_t player);

} // namespace FfccMenus

bool FfccSoloOnTitle();                    // the title menu's cursor is on the game for one
extern "C" bool FfccPadConnected(uint32_t port);               // hle/input/pad.cpp
void FfccSetQuarter(int quarter);                              // gx_transform.cpp: 0-3 draws into that quarter of the screen, -1 all of it
