// The game's own screen for a new character: in the caravan's camp, and over the world map's page "who plays".
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void MakeFrame(CpuContext* ctx);        // with the game's menus: runs the screen while the menu wants it

// What the menu says and hears (online_menu.cpp).
struct MakeOrder { bool wanted = false, map = false; int slot = 0, player = 0; std::vector<Character> others; };    // others: in their places; map: the game has them
MakeOrder MakeWanted();
uint16_t TakeMakeButtons();
void MakeDone(const Character* c);      // nothing: they stepped back
std::string PlainName(const std::string& name);     // in the letters that may leave this PC
void TypeName(bool on);                 // the keyboard types letters now
std::vector<std::pair<int, uint32_t>> TakeKeys();

// The game's side (online_hooks.cpp).
void MakeCharacter(CpuContext* ctx, const Character& c, uint32_t slot);
void PressPads(uint16_t buttons);       // for the game's own menus; 0: nobody presses anything

} // namespace FfccOnline
