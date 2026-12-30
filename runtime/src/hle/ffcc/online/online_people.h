// Everyone else in the same town or dungeon, drawn as real characters with the game's own models.
#pragma once
#include "../ffcc_smooth.h"

#include <cstdint>
#include <string>

struct CpuContext;

namespace FfccOnline {

void PeopleFrame(CpuContext* ctx, bool out);            // once per game frame, before models are drawn
void PeopleWaiting();                                   // in its place while the menus hold the game: friends keep hearing from us
void PeopleNames(CpuContext* ctx);                      // over the finished picture
void PeopleMemory(FfccSmooth::Regions& used);           // what the friends use of the memory outside the game's own
void PeopleGone(CpuContext* ctx);                       // the scene is about to be thrown away
std::string SceneName();                                // the running script, e.g. "village_0"
bool FriendStanding(const std::string& scene);           // somebody of the caravan is here and on their feet
void ShowNotice(const std::string& text, int seconds);  // in online_hooks.cpp
bool FriendHand(const std::string& id, int slot, float (&at)[3]);     // where a friend holds things; false: not seen here
bool IsTown(const std::string& scene);

} // namespace FfccOnline
