// What the online menus share with the hooks around them (online_hooks.cpp).
#pragma once
#include "online_client.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct CpuContext;

namespace FfccOnline {

// GameCube pad bits, as the game uses them.
enum Button : uint16_t {
    kLeft = 1, kRight = 2, kDown = 4, kUp = 8, kTriggerR = 0x20, kTriggerL = 0x40, kA = 0x100, kB = 0x200, kX = 0x400, kY = 0x800, kStart = 0x1000,
};

void OpenMenu();
bool MenuOpen();
void MenuInput(uint16_t pressed);          // once per game frame, repeats included
void DrawMenu(CpuContext* ctx);

// Typing: the window hands key presses over while a text field is open.
bool Typing();
void TypeKey(int scancode, uint32_t character);

// The menu's answers to the hooks.
enum class Choice { None, Local, SetOut };
Choice TakeChoice();
std::string TradeName(int trade);          // read from the game's own tables

// Local multiplayer's roster: one player makes a character, full screen. done gets nothing when they step back.
void CreateLocal(int player, std::vector<Character> others, std::function<void(const Character*)> done);
bool CreatingLocal();
void StopCreating();

// The journey that starts with "Set out".
struct Journey { Caravan caravan; Character who; std::vector<uint8_t> progress; bool opening = false, together = false, join = false; };   // together: several players on this PC; join: straight to the friends
Journey& CurrentJourney();

} // namespace FfccOnline
