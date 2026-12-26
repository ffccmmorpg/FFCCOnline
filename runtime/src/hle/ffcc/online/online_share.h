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
void ShareAlone();                                      // nobody of the caravan is here any more
void ShareGone();                                       // the scene is thrown away
void ShareState(uint32_t object, int state);            // CGPrgObj::changeStat, before it happens
void ShareKeyOf(CpuContext* ctx, uint32_t monster);      // a monster killed before we came: leave the key it held
float ShareFade();                                      // 0..1: how dark the picture is while leaving with a friend

} // namespace FfccOnline
