// Clouds of particles (pppRyjDrawMegaBirth): spores, sparks, mist.
// The game sets up the picture and the corners' layout anew for every particle. Inside one cloud only the place and the colour
// change in between, so the setup of the particle before still holds if it had the same picture.
#if defined(RECOMP_PROJECT_FFCC)
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

extern "C" {
void func_80054440(CpuContext*);                        // pppSetBlendMode
void func_80065A94(CpuContext*);                        // pppDrawShp
void func_80082370(CpuContext*);                        // pppRyjDrawMegaBirth
void GX__CallDisplayList_80172f64(uint32_t listAddr, uint32_t nbytes);
}

namespace {
bool g_inCloud = false;
uint32_t g_materials = 0, g_picture = 0;                // of the particle before, 0: none yet
} // namespace

extern "C" void cloud_draw_80082370(CpuContext* ctx) {
    g_inCloud = true; g_materials = 0;
    func_80082370(ctx);
    g_inCloud = false;
}
REGISTER_NATIVE_FUNCTION_AS(0x80082370, cloud_draw_80082370, "cloud_draw_80082370");

extern "C" void particle_draw_80065a94(CpuContext* ctx) {
    const uint32_t shape = ctx->gpr[3], materials = ctx->gpr[4], blend = ctx->gpr[5] & 0xFF;
    const uint32_t picture = Memory::Read8(shape + 10);
    const int16_t count = int16_t(Memory::Read16(shape + 2));
    if (!g_inCloud || materials != g_materials || picture != g_picture) {
        func_80065A94(ctx);
        g_materials = materials; g_picture = picture;
        return;
    }
    for (int i = 0; i < count; ++i) {
        const uint32_t entry = shape + 8 + uint32_t(i) * 8;
        if (blend == 0xFF) { ctx->gpr[3] = Memory::Read8(entry); func_80054440(ctx); }
        GX__CallDisplayList_80172f64(Memory::Read32(entry + 4), 0x60);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80065A94, particle_draw_80065a94, "particle_draw_80065a94");
#endif
