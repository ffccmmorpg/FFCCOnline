// Pictures between two game frames, see ffcc_smooth.cpp.
#pragma once
#include <cstdint>
#include <utility>
#include <vector>

struct CpuContext;

namespace FfccSmooth {
using Regions = std::vector<std::pair<uint32_t, uint32_t>>;   // address, size

bool Drawing();                 // a picture between two game frames is being drawn: nothing may be counted or kept
float Part();                          // while drawing: how far it is on the way to this game frame, 0 to 1
int Picture();                  // which one after the game frame, from 1
uint32_t Tick();                // game frames so far
bool Cut();                     // the camera jumped in this game frame: everything is where it is, nothing on its way
bool WorldTurned();             // the title screen or world map went on to another screen while drawing: nothing in between
void Reset();                   // the scene is thrown away: there is no earlier game frame to go on from
bool Enabled();
void SetEnabled(bool on);

// What a CMemory stage has in use: from its start to the end of its last used block.
std::pair<uint32_t, uint32_t> StageUsed(uint32_t stage);

} // namespace FfccSmooth
