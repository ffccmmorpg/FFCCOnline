// What a level remembers: floor plates, magic switches, gates, lifts, the desert's riddle.
//
// Every PC runs the level's own scripts. Only what set them off is passed on: who stands on what, which switch was
// hit. The variables the scripts keep their lasting state in are told as well, for those who come later.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void LevelHear(CpuContext* ctx, const Told& told);
void LevelFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void LevelGone();
void LevelForget();                 // gates and switches as if nobody had been here
int LevelDice(int below);           // what a throw has to come to, the same on every PC; -1: any

} // namespace FfccOnline
