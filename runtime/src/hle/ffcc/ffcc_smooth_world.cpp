// Smooth motion on the title screen, the world map and its menus (CMenuPcs::drawWorld).
// Everything there slides and fades by counters of whole game frames, and most of them count while drawing. So what the
// game drew is noted, call by call: pictures, colours and filters. A picture in between makes the same calls, and each
// gets what is between its call in the last game frame and in this one.
#if defined(RECOMP_PROJECT_FFCC)
#include "abi_bridge.h"
#include "ffcc_smooth.h"
#include "ffcc_wide.h"
#include "hle_stubs.h"
#include "memory.h"

#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace FfccOnline { void PaintCorner(CpuContext* ctx); }     // online_stand.cpp
extern "C" {
void func_800FC0B0(CpuContext*); void func_800955DC(CpuContext*); void func_800958FC(CpuContext*);
void func_800EAB98(CpuContext*); void func_800EAD94(CpuContext*); void func_800E9BA0(CpuContext*);
void GX__SetChanMatColor_80170474(uint32_t channel, uint32_t colour);
}

namespace {
constexpr uint32_t kWorldMenus = 0x802EA1C0u, kFadeMode = 0x8032E8ACu, kStateSize = 0x48;
using Values = std::array<float, 5>;
using Calls = std::unordered_map<uint64_t, Values>;
Calls g_worldWas, g_worldNow;
std::unordered_map<uint64_t, uint32_t> g_worldTimes;       // how often a call was made in this picture so far
uint32_t g_worldTick = 0;
bool g_inWorld = false, g_worldKnown = false, g_worldTurned = false;
struct { uint32_t at = 0; uint8_t state[kStateSize] = {}, fade = 0; } g_worldStart;       // the counters before the game drew

uint64_t WorldKey(uint32_t kind, uint32_t from, float u = 0, float v = 0) {
    uint32_t a, b;
    std::memcpy(&a, &u, 4); std::memcpy(&b, &v, 4);
    const uint64_t key = (uint64_t(from) << 32 | kind) * 0x9E3779B97F4A7C15ull ^ (uint64_t(a) << 32 | b) * 0xC2B2AE3D27D4EB4Full;
    return key + g_worldTimes[key]++ * 0x165667B19E3779F9ull;
}
// Notes what the game draws; in a picture in between, puts what belongs there in its place. The pictures on the way to a
// game frame come before the game has drawn it, so they can only show the way to the one before. The game's own picture
// then shows that one, too, or everything would step forward in it and back again after it.
void Pass(uint64_t key, Values& values, float furthest, bool fromNothing = false) {
    if (!FfccSmooth::Drawing()) {
        g_worldNow[key] = values;
        if (!FfccSmooth::Enabled() || !g_worldKnown) return;
        const auto was = g_worldWas.find(key);
        if (was == g_worldWas.end()) { if (fromNothing) values[3] = 0; return; }
        for (size_t i = 0; i < values.size(); ++i) if (std::fabs(values[i] - was->second[i]) > furthest) return;
        values = was->second;
        return;
    }
    const auto now = g_worldNow.find(key);
    if (now == g_worldNow.end()) return;
    const auto was = g_worldKnown ? g_worldWas.find(key) : g_worldWas.end();
    Values from = now->second;
    if (was != g_worldWas.end()) from = was->second;
    else if (fromNothing) from[3] = 0;
    for (size_t i = 0; i < values.size(); ++i) if (std::fabs(now->second[i] - from[i]) > furthest) from = now->second;
    for (size_t i = 0; i < values.size(); ++i) values[i] = from[i] + (now->second[i] - from[i]) * FfccSmooth::Part();
}
constexpr uint32_t kHandDrawn = 0x800EE828u, kHandDrawnEnd = kHandDrawn + 0x100;      // CMenuPcs::DrawCursor
// Whoever has a hand drawn: where two are chosen from, the first one is only drawn in every other frame, and the second would
// be taken for it. The caller's address is in the stack frame above DrawCursor's.
uint32_t DrawnFor(const CpuContext* ctx) {
    if (ctx->lr < kHandDrawn || ctx->lr >= kHandDrawnEnd) return ctx->lr;
    return Memory::Read32(Memory::Read32(ctx->gpr[1]) + 4);
}
void PassRect(CpuContext* ctx, uint32_t kind, uint32_t places, uint32_t texture) {     // the first `places` floats say where
    Values v{};
    for (uint32_t i = 0; i < places; ++i) v[i] = float(ctx->fpr[1 + i].d);
    Pass(WorldKey(kind, DrawnFor(ctx), float(ctx->fpr[texture].d), float(ctx->fpr[texture + 1].d)), v, 250);
    for (uint32_t i = 0; i < places; ++i) ctx->fpr[1 + i].d = v[i];
}
} // namespace

namespace FfccSmooth { bool WorldTurned() { return g_worldTurned && g_worldTick == Tick(); } }

extern "C" void world_draw_800fc0b0(CpuContext* ctx) {
    const uint32_t at = Memory::Read32(kWorldMenus + 0x82C);
    const bool between = FfccSmooth::Drawing(), usable = at >= 0x80000000u && at < 0x81800000u - kStateSize;
    if (!usable) { g_worldKnown = false; g_worldTurned = false; func_800FC0B0(ctx); return; }
    g_worldTimes.clear();
    if (between) {
        if (g_worldStart.at == at && g_worldTick == FfccSmooth::Tick()) {        // put back with the rest of the memory
            for (uint32_t i = 0; i < kStateSize; ++i) Memory::Write8(at + i, g_worldStart.state[i]);
            Memory::Write8(kFadeMode, g_worldStart.fade);
        }
    } else {
        g_worldKnown = g_worldTick + 1 == FfccSmooth::Tick();
        g_worldTick = FfccSmooth::Tick();
        g_worldWas.swap(g_worldNow); g_worldNow.clear();
        g_worldStart.at = at; g_worldStart.fade = Memory::Read8(kFadeMode);
        for (uint32_t i = 0; i < kStateSize; ++i) g_worldStart.state[i] = Memory::Read8(at + i);
    }
    g_inWorld = true;
    func_800FC0B0(ctx);
    g_inWorld = false;
    if (!between) {                                                    // on to another screen: that must happen only once
        g_worldTurned = false;
        for (const uint32_t i : {8u, 0xEu, 0x10u, 0x1Cu, 0x20u}) for (uint32_t k = 0; k < (i == 8 ? 1 : 2); ++k) g_worldTurned |= Memory::Read8(at + i + k) != g_worldStart.state[i + k];
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x800FC0B0, world_draw_800fc0b0, "world_draw_800fc0b0");

static bool AllAcross(const CpuContext* ctx) { return ctx->fpr[1].d <= 0 && ctx->fpr[1].d + ctx->fpr[3].d >= 640; }      // widescreen: goes to the edges
extern "C" void world_rect_800955dc(CpuContext* ctx) { if (g_inWorld) PassRect(ctx, 1, 4, 5); FfccWide::Screen whole(AllAcross(ctx)); func_800955DC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800955DC, world_rect_800955dc, "world_rect_800955dc");
extern "C" void world_rect_800958fc(CpuContext* ctx) { FfccOnline::PaintCorner(ctx); if (g_inWorld) PassRect(ctx, 1, 4, 5); FfccWide::Screen whole(AllAcross(ctx)); func_800958FC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800958FC, world_rect_800958fc, "world_rect_800958fc");
extern "C" void world_rect2_800ead94(CpuContext* ctx) { if (g_inWorld) PassRect(ctx, 2, 4, 5); FfccWide::Screen whole(AllAcross(ctx)); func_800EAD94(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800EAD94, world_rect2_800ead94, "world_rect2_800ead94");
extern "C" void world_rect3d_800eab98(CpuContext* ctx) { if (g_inWorld) PassRect(ctx, 3, 5, 6); func_800EAB98(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800EAB98, world_rect3d_800eab98, "world_rect3d_800eab98");

extern "C" void world_filter_800e9ba0(CpuContext* ctx) {
    if (g_inWorld) {
        Values v{float(ctx->gpr[4] & 0xFF), float(ctx->gpr[5] & 0xFF), float(ctx->gpr[6] & 0xFF), float(ctx->gpr[7] & 0xFF)};
        Pass(WorldKey(4, uint32_t(v[0])), v, 256, true);
        ctx->gpr[7] = uint32_t(std::lround(v[3]));
    }
    FfccWide::Screen whole;
    func_800E9BA0(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800E9BA0, world_filter_800e9ba0, "world_filter_800e9ba0");

extern "C" void colour_801a3974(CpuContext* ctx) {
    const uint32_t at = ctx->gpr[4], was = g_inWorld ? Memory::Read32(at) : 0;
    if (g_inWorld) {
        Values v{float(was >> 24), float(was >> 16 & 0xFF), float(was >> 8 & 0xFF), float(was & 0xFF)};
        Pass(WorldKey(5 + ctx->gpr[3], ctx->lr), v, 256);
        Memory::Write32(at, uint32_t(std::lround(v[0])) << 24 | uint32_t(std::lround(v[1])) << 16 | uint32_t(std::lround(v[2])) << 8 | uint32_t(std::lround(v[3])));
    }
    GX__SetChanMatColor_80170474(ctx->gpr[3], at);
    if (g_inWorld) Memory::Write32(at, was);
}
REGISTER_NATIVE_FUNCTION_AS(0x801A3974, colour_801a3974, "colour_801a3974");
#endif
