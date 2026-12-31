// For tests: a player outside the game. WIICOMPILED_BOT=<name> opens a piece of shared memory, "Local\ffcc-bot-<name>".
// The game writes there what it is doing, once per game frame, and reads from there what the controllers are doing.
// That is all: nothing here changes the game, so whoever plays through it can only do what a player can.
// The other side is scripts/ffcc/bot/ in this repository.
#pragma once
#include <cstdint>
#include <string>

struct CpuContext;

namespace FfccOnline {
void BotFrame(CpuContext* ctx);                                            // once per game frame, after the controllers were read
std::string BotMenu();                                                     // online_menu.cpp: our own menus as JSON
std::string BotOptions();                                                  // online_options.cpp
}
bool FfccBotPad(int port, uint16_t& buttons, int8_t& x, int8_t& y);        // false: nobody plays with this controller through here
