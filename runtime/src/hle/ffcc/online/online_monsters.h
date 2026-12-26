// Monsters shared by the members of a caravan.
//
// Every PC runs the whole dungeon, but only one decides what a monster does: the one whose player is closest to it.
// The others let their copy of the monster follow. Hits count at once on the PC of whoever lands them and are passed
// on, so nobody waits for the network to hit, to dodge or to get hurt. Loot falls for everyone.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void MonstersFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void MonstersGone();

} // namespace FfccOnline
