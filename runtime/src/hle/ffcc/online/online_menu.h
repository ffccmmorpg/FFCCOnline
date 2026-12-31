// What the online menus share with the hooks around them (online_hooks.cpp).
#pragma once
#include "online_client.h"
#include "online_link.h"

#include <algorithm>
#include <array>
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
void CloseMenu();                       // the journey is over: the next one starts at the first page
void OpenByLink(const JoinLink& link);     // straight to that caravan; asks first when this player is in another one's camp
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

// Local multiplayer's roster: one player makes a character for that place. done gets nothing when they step back.
void CreateLocal(int player, int slot, std::function<void(const Character*)> done);
bool CreatingLocal();                      // in the game, not in the camp
void StopCreating();

// The camp: players 2 to 4 of this PC press A to come along.
int MenuPlayer();                          // whose controller the menu listens to
void MenuOther(int player, uint16_t pressed);
bool InRecord(const std::vector<uint8_t>& data, int slot);     // Character::data: is there somebody in this place?

// The journey that starts with "Set out".
bool Mine(const Member& m);                  // is that this PC?
struct Journey { Caravan caravan; Character who; std::vector<uint8_t> progress; bool opening = false, join = false; std::array<int, 4> party{0, -1, -1, -1}; int Players() const { return int(std::count_if(party.begin(), party.end(), [](int s) { return s >= 0; })); } };   // join: straight to the friends; party: each player's place in the record
Journey& CurrentJourney();

} // namespace FfccOnline
