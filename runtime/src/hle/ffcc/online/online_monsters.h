// Monsters shared by the members of a caravan.
//
// Every PC runs the whole dungeon, but only the host's decides what a monster does. There every friend stands among the
// players (online_stand.h), so enemies go for whoever they would go for if all sat at one PC. The other PCs let their
// copy of the monster follow; if the host falls silent, another PC takes over at once. Hits count at once on the PC of whoever lands them and are passed
// on, so nobody waits for the network to hit, to dodge or to get hurt. Loot falls for everyone.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void MonstersFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void MonstersGone(bool prizesStay = false);
// What a monster is called on every PC. A level holds more monsters for several local players, so their numbers differ
// from PC to PC; where they stood at first does not.
int64_t MonsterName(int slot);
int MonsterSlot(int64_t name);      // -1: there is none here
// Before the caravan leaves a level, its script lets the dead come back and puts gates and switches back. From then on
// nothing about them is told or believed, or the next visit would begin with a friend's memory of this one.
bool LevelEnding();
void ForgetLevel();                 // the same for whoever is taken along without that script

} // namespace FfccOnline
