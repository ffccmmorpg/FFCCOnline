// Everyone else in the same town or dungeon, drawn as real characters with the game's own models.
#pragma once
#include "../ffcc_smooth.h"

#include <cstdint>
#include <string>
#include <vector>

struct CpuContext;

namespace FfccOnline {

void PeopleFrame(CpuContext* ctx, bool out);            // once per game frame, before models are drawn
void PeopleWaiting();                                   // in its place while the menus hold the game: friends keep hearing from us
void PeopleNames(CpuContext* ctx);                      // once in every picture: over the finished one, or before a message window that covers them
void PeopleNoNames();                                   // a new picture begins
void PeopleMemory(FfccSmooth::Regions& used);           // what the friends use of the memory outside the game's own
// Things of ours that are drawn like characters, from the same memory (the carts in online_ghosts.cpp).
struct Figure {
    uint32_t body = 0;
    float matrix[12] = {};
    int motion = 0;
    float* frame = nullptr;                             // runs on by itself; starts again at the motion's end
    float alpha = 1, depth = 0;
    bool visible = false;
};
uint32_t FigureLoad(CpuContext* ctx, int kind, int number);                  // 0: there is none, or no room for it
bool FigureMotion(CpuContext* ctx, uint32_t body, int slot, const char* name, int kind, int number);
void FigureDrop(CpuContext* ctx, uint32_t& body);
void FiguresPose(CpuContext* ctx, const std::vector<Figure>& figures, uint32_t flags, float shade);          // all of this frame's; flags, shade: of something the game shows
void FigureLens(float (&view)[12], float (&proj)[16]);
bool FigureOnScreen(float x, float y, float z, float& sx, float& sy, float& depth);       // in the menus' 640x448 space
void PeopleGone(CpuContext* ctx, bool prizesStay = false);                       // the scene is about to be thrown away
bool OnMap();                                           // the world map is there, and play goes on
std::string SceneName();                                // the running script, e.g. "village_0"
bool FriendStanding(const std::string& scene);           // somebody of the caravan is here and on their feet, or loading; every frame
void ShowNotice(const std::string& text, int seconds);  // in online_hooks.cpp
bool FriendHand(const std::string& id, int slot, float (&at)[3]);     // where a friend holds things; false: not seen here
bool IsTown(const std::string& scene);

} // namespace FfccOnline
