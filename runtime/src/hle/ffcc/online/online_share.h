// The things a caravan has only once: its chalice and moogle, keys, treasure, spells cast together, the way out.
//
// Each thing has one keeper, the PC whose player touched it last; the others let their copy follow. What is taken,
// opened or cast is told to everybody and happens there through the game's own scripts.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void ShareHear(CpuContext* ctx, const Told& told, const Scene& around);
void ShareFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void ShareTest(CpuContext* ctx);                        // for tests: WIICOMPILED_ONLINE_DO=<file> with orders
void ShareAlone(CpuContext* ctx);                                      // nobody of the caravan is here any more
void ShareGone();                                       // the scene is thrown away
void ShareForget();                                     // a level begins anew, with all its loot
void ShareState(uint32_t object, int state);            // CGPrgObj::changeStat, before it happens
void ShareKeyOf(CpuContext* ctx, uint32_t monster);      // a monster killed before we came: leave the key it held
uint32_t ScriptGlobal(int n);                            // addresses of the scripts' own variables
uint32_t ScriptVar(uint32_t object, int n);
int ScriptClass(const char* className);                  // -1: this scene has none
std::string ScriptClassName(uint32_t object);
void ScriptCall(CpuContext* ctx, uint32_t object, const char* name, std::initializer_list<uint32_t> args);     // a script's own function
uint32_t ScriptObject(const char* className, int number);     // the object its script counts as `number`; 0: none
void ShareLetGo(CpuContext* ctx, uint32_t stand);        // a friend's model is about to go: nothing may hang on it
bool ChaliceHeld();                                     // somebody carries it, wherever he plays
void MoogleTo(float x, float y, float z, float step);    // the moogle with the chalice comes there, on the PC that keeps it
float ChaliceCircle();                                  // how much wider than in the original
float ShareFade();                                      // 0..1: how dark the picture is while leaving with a friend
void ShareDark(CpuContext* ctx, bool below = false);    // draws that; below: under a message that the game has open

} // namespace FfccOnline
