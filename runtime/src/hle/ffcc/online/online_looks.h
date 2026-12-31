// More looks for the players' characters: the remaster's fifth one for every people, and the characters its crystals turn you into.
//
// scripts/ffcc/remaster/looks.py makes them from the player's own copy of the remaster, into UserData/looks. The character and its
// save stay as they are: what somebody wears is noted on this PC, and only the model that is loaded for them is another one.
#pragma once
#include <cstdint>

struct CpuContext;

namespace FfccOnline {

bool LooksThere();                          // there are any on this PC
bool LookThere(int number);                 // a model's number
int LookOn(uint32_t body);                  // what a character handle shows instead of its own model; 0: nothing else

void LookMoves(uint32_t body, int as);       // a character handle with another look moves like this model
void LooksFit(uint32_t model);              // after a model's bones were placed: one with another look keeps its own proportions

void LooksPads(CpuContext* ctx, bool map, bool options);    // after the controllers were read; map: the world map, before setting out; options: player 1's Z opens the caravan's options
void LooksFaces();                          // the prizes' page was made: its round pictures are framed for each people
void LooksLoot();                           // a level is done and the prizes are laid out: some levels have a crystal among them
void LooksOpen(CpuContext* ctx, uint32_t player);
bool LooksOpen();
bool LooksOpen(uint32_t player);
bool LooksHold();                           // the world is to stand still for the page, but for the moment that a new look needs to appear
void LooksDraw(CpuContext* ctx, bool map, bool options);

// The moogles in their nests turn people into others, as in the remaster: what they ask has one line more.
uint32_t LooksAsk(uint32_t window, uint32_t text, int number);      // a window is about to open; returns the text it should show
void LooksAsked(CpuContext* ctx, uint32_t window);                  // after a window was worked out

} // namespace FfccOnline
