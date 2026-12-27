// What the buttons are called on whatever each player holds: a keyboard, or one of the many controllers.
#pragma once
#include <cstdint>
#include <string>

struct CpuContext;

namespace FfccControls {
void Watch();                                              // once per reading of the controllers: who uses what, and F1
std::string Name(uint32_t port, uint16_t button);          // a GameCube button (PAD_BUTTON_...); empty: nothing does that
std::string Hint(const std::string& text, int port = -1);  // "A: Join   B: Back" in the words of the device; -1: the one last used
void Draw(CpuContext* ctx, bool invite);                   // the page that F1 opens; invite: say that there is one
}
