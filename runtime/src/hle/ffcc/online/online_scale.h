// Enemies for the whole caravan.
//
// The game gives monsters more health for every player and puts more of them into a level, but it only counts who plays
// on this PC. Here it counts everybody who travels together, four at most as in the original.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

int LocalPlayers();                 // who plays on this PC, 1 to 4
int CaravanPlayers();                   // everybody who is out with the caravan, 0: nobody
int LevelPlayers();                 // for how many this level was filled with monsters; 0: not by us
void ScaleFrame(const Scene& around, const std::string& area, int players);     // players: ours in this level

} // namespace FfccOnline
