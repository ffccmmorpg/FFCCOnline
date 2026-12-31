// The flight over a level at its start, and online the story's opening. A lone player leaves it with Start, as in the original, where one player's Start
// ended it for everybody. With company everybody has to press it, on this PC and on the others.
#pragma once
#include "online_client.h"

#include <string>

struct CpuContext;

namespace FfccOnline {

void SkipPads(bool online);                              // before anything else looks at the controllers
bool SkipPress();                                        // after everything else has: everybody wants to
std::string SkipArea(const std::string& scene);          // empty when there is no intro
void SkipDraw(CpuContext* ctx);

} // namespace FfccOnline
