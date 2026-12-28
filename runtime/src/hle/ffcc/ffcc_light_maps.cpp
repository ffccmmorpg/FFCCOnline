// The pictures of a lit ball that bumpy surfaces take their light from (CLightPcs::CBumpLight::MakeLightMap).
// The game works out the ball's 2112 corners anew for each of them, every picture; here it is one list that is made once.
#if defined(RECOMP_PROJECT_FFCC)
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

#include <cmath>
#include <cstdlib>

extern "C" {
void func_80048644(CpuContext*);
void GX__CallDisplayList_80172f64(uint32_t listAddr, uint32_t nbytes);
void GX__SetTexCopySrc_8016f478(uint32_t l, uint32_t t, uint32_t w, uint32_t h);
void GX__SetTexCopyDst_8016f4dc(uint32_t w, uint32_t h, uint32_t f, uint32_t m);
void GX__CopyTex_8016fd74(uint32_t da, uint32_t c);
}

namespace {
constexpr uint32_t kBall = 0x96F00000u, kStrips = 32, kCorners = 33 * 2, kBallSize = kStrips * (3 + kCorners * 24);   // MEM2: a GameCube game never uses it
constexpr uint32_t kListSize = (kBallSize + 31) & ~31u;
constexpr uint32_t kCamera = 0x802687A8u;

struct V { float x, y, z; };
V Read(uint32_t at) { return {::Memory::ReadFloat32(at), ::Memory::ReadFloat32(at + 4), ::Memory::ReadFloat32(at + 8)}; }
V Unit(V v) { const float l = 1.0f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); return {v.x * l, v.y * l, v.z * l}; }
V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void MakeBall() {
    uint32_t at = kBall;
    const auto corner = [&](uint32_t strip, uint32_t step) {
        const float x = 2.0f * float(strip) / 32.0f - 1.0f, y = 2.0f * float(step) / 32.0f - 1.0f, from = y * y + x * x;
        for (const float f : {x, y, -2.0f, x / 0.8f, y / 0.8f, from < 1.0f ? std::sqrt(1.0f - from) : 0.0f}) { ::Memory::WriteFloat32(at, f); at += 4; }
    };
    for (uint32_t strip = 0; strip < kStrips; ++strip) {
        ::Memory::Write8(at, GX_TRIANGLESTRIP | GX_VTXFMT0); ::Memory::Write16(at + 1, kCorners); at += 3;
        for (uint32_t step = 0; step <= 32; ++step) { corner(strip, step); corner(strip + 1, step); }
    }
    while (at < kBall + kListSize) ::Memory::Write8(at++, 0);
}
} // namespace

extern "C" void light_map_80048644(CpuContext* ctx) {
    const uint32_t light = ctx->gpr[3], pictures = ::Memory::Read32(light + 0xB4);
    if (pictures == 0) return;
    static const bool original = std::getenv("WIICOMPILED_LIGHT_MAPS") != nullptr;      // =original, to compare
    if (original) { func_80048644(ctx); return; }
    static bool made = false;
    if (!made) { MakeBall(); made = true; }

    EnsureAuroraFrameActive();
    const auto grey = [&](int i) { const uint8_t v = ::Memory::Read8(light + 0x68 + i); return GXColor{v, v, v, v}; };
    GXSetChanAmbColor(GX_COLOR0, grey(0)); GXSetChanMatColor(GX_COLOR0, grey(1));
    GXSetChanAmbColor(GX_ALPHA0, grey(2)); GXSetChanMatColor(GX_ALPHA0, grey(3));

    const uint8_t target = ::Memory::Read8(light + 0xB2);
    float place[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}, turn[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    V to = Read(light + 0x38);
    if (::Memory::Read8(light + 0xB1) == 1) {
        place[2][3] = -4.0f;
        const V look = Unit({-to.x, -to.y, -to.z}), right = Unit(Cross({0, 1, 0}, look)), up = Cross(look, right);
        const V aim = Read(light + 0x10), eye = Read(kCamera + 0xE0), seen = Unit({aim.x - eye.x, aim.y - eye.y, aim.z - eye.z}), n = Unit(to);
        const float by = target == 1 ? 8.0f : 1.0f;
        const V half = Unit({n.x + (seen.x - n.x) * by, n.y + (seen.y - n.y) * by, n.z + (seen.z - n.z) * by});
        to = {Dot(right, half), Dot(up, half), Dot(look, half)};
    }
    GXLoadPosMtxImm(place, 0);
    GXLoadNrmMtxImm(turn, 0);

    const uint32_t size = GXGetTexBufferSize(64, 64, GX_TF_IA8, GX_FALSE, 0);
    for (uint32_t i = 0, n = ::Memory::Read8(light + 0xB3); i < n; ++i) {
        constexpr float kSharp[4] = {48.0f, 128.0f, 256.0f, 512.0f};
        const float sharp = (target == 1 ? ::Memory::ReadFloat32(light + 0x48) : kSharp[i & 3]) / 2.0f;
        GXLightObj lamp{};
        GXInitSpecularDir(&lamp, to.x, to.y, to.z);
        GXInitLightColor(&lamp, GXColor{0x88, 0x88, 0x88, 0xFF});
        GXInitLightAttn(&lamp, 0.0f, 0.0f, 1.0f, sharp, 0.0f, 1.0f - sharp);
        GXLoadLightObjImm(&lamp, GX_LIGHT0);
        GX__CallDisplayList_80172f64(kBall, kListSize);
        GX__SetTexCopySrc_8016f478(0, 0, 64, 64);
        GX__SetTexCopyDst_8016f4dc(64, 64, GX_TF_IA8, GX_FALSE);
        GX__CopyTex_8016fd74(pictures + i * size, GX_TRUE);
        GXPixModeSync();
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80048644, light_map_80048644, "light_map_80048644");
#endif
