// Everyone else in the same town or dungeon, drawn as real characters with the game's own models.
#pragma once
#include <cstdint>
#include <string>

struct CpuContext;

namespace FfccOnline {

void PeopleFrame(CpuContext* ctx, bool travelling);     // once per game frame, before models are drawn
void PeopleNames(CpuContext* ctx);                      // over the finished picture
void PeopleGone(CpuContext* ctx);                       // the scene is about to be thrown away
std::string SceneName();                                // the running script, e.g. "village_0"
bool IsTown(const std::string& scene);

} // namespace FfccOnline
