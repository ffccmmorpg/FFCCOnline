// The game's own page "who plays" with its eight places, for choosing a character in the online menus.
#pragma once
#include "online_client.h"

#include <array>
#include <optional>

struct CpuContext;

namespace FfccOnline {

void SlotsFrame(CpuContext* ctx);       // with the game's menus: draws the page while the menu wants it

// What the menu says (online_menu.cpp).
struct SlotsOrder {
    bool wanted = false;
    int player = 0;                                     // whose ring it is
    std::array<std::optional<Character>, 8> who;
    std::array<int, 4> at{-1, -1, -1, -1};              // where the players' rings are
};
SlotsOrder SlotsWanted();
void DrawOverSlots(CpuContext* ctx);    // help, questions, letters

} // namespace FfccOnline
