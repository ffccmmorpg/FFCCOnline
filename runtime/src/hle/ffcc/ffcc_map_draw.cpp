// The map in few, large draws (COctTree::DrawTypeMeshFlag_r).
// The game cuts its maps into boxes and draws the visible ones one by one, each with its lights, its shadows and all its
// materials set up anew. Here the visible boxes are gathered first; solid pieces with the same lights, shadows and material
// then go out together, set up once. See-through pieces depend on what is behind them: they keep their place in the order.
#if defined(RECOMP_PROJECT_FFCC)
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

#include <algorithm>
#include <cstdlib>
#include <unordered_map>
#include <vector>

extern "C" {
void func_8002EBC0(CpuContext*);                        // COctTree::DrawTypeMeshFlag_r
void func_8002EF24(CpuContext*);                        // CMaterialMan::LockEnv
void func_8002EF48(CpuContext*);                        // CMaterialMan::InitEnv
void func_80036C38(CpuContext*);                        // CCameraPcs::SetFullScreenShadow
void func_8003E660(CpuContext*);                        // CMaterialMan::SetShadowBit32
void func_80048EF8(CpuContext*);                        // CLightPcs::SetBit32
void func_800293C8(CpuContext*);                        // CMapObj::SetDrawEnv
void func_800287A0(CpuContext*);                        // CPtrArray<CMaterial*>::operator[]
void func_800436AC(CpuContext*);                        // CMaterialMan::SetBlendMode
void func_8003FDF0(CpuContext*);                        // CMaterialMan::SetMaterial
void GX__CallDisplayList_80172f64(uint32_t listAddr, uint32_t nbytes);
}

namespace {
using ::Memory;
constexpr uint32_t kMaterialMan = 0x80268C70u, kCamera = 0x802687A8u, kLights = 0x80268F88u, kMaterialSet = 0x80245764u + 0x20000u + 5076u;

struct Piece { uint32_t node, list, size; uint16_t material, group; };          // group: pieces of one group may change places
std::vector<Piece> g_pieces;
std::vector<uint32_t> g_nodes;

template <class... A> uint32_t Call(CpuContext* ctx, void (*f)(CpuContext*), A... a) {
    int r = 3;
    ((ctx->gpr[r++] = uint32_t(a)), ...);
    f(ctx);
    return ctx->gpr[3];
}

void Gather(uint32_t node) {
    if (Memory::Read16(node + 0x3C) != 0 && (Memory::Read32(node + 0x40) & 1) != 0) g_nodes.push_back(node);
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t child = Memory::Read32(node + 0x1C + i * 4);
        if (child == 0) return;
        Gather(child);
    }
}

void SetUpBox(CpuContext* ctx, uint32_t object, uint32_t node) {
    Call(ctx, func_8002EF48, kMaterialMan);
    if (Memory::Read8(object + 0x22) != 0) Call(ctx, func_80036C38, kCamera, object + 0xB8, 0);
    if (Memory::Read32(object + 0x3C) != 0) Call(ctx, func_8003E660, kMaterialMan, 1, node + 0x48, object + 0xB8);
    Call(ctx, func_8002EF24, kMaterialMan);
    Call(ctx, func_80048EF8, kLights, 1, node + 0x44);
    Call(ctx, func_800293C8, object);
}
} // namespace

extern "C" void map_boxes_8002ebc0(CpuContext* ctx) {
    static const bool original = std::getenv("WIICOMPILED_MAP") != nullptr;             // =original, to compare
    const uint32_t tree = ctx->gpr[3], object = Memory::Read32(tree + 8);
    if (original || Memory::Read8(object + 0x27) != 0) { func_8002EBC0(ctx); return; }

    g_nodes.clear();
    Gather(ctx->gpr[4]);
    if (g_nodes.empty()) return;
    const uint32_t mesh = Memory::Read32(object + 0xC), lists = Memory::Read32(mesh + 0x40), materials = Memory::Read32(kMaterialSet);
    const bool fading = Memory::Read8(kMaterialMan + 0x207) != 0xFF;

    static std::vector<int8_t> solid;                                                   // per material: may it change places?
    solid.assign(solid.size(), -1);
    g_pieces.clear();
    uint16_t group = 0;
    bool open = true;
    for (const uint32_t node : g_nodes) {
        const uint32_t first = Memory::Read16(node + 0x3E), count = Memory::Read16(node + 0x3C);
        for (uint32_t entry = lists + first * 16, i = 0; i < count; ++i, entry += 16) {
            const uint32_t size = Memory::Read32(entry);
            if (size == 0) continue;
            const uint16_t material = Memory::Read16(entry + 8);
            if (material >= solid.size()) solid.resize(material + 1, -1);
            if (solid[material] < 0) {
                const uint8_t mode = Memory::Read8(Call(ctx, func_800287A0, materials + 8, material) + 0xA0);
                solid[material] = !fading && (mode == 0 || mode == 4);
            }
            if (!solid[material] || !open) ++group;
            open = solid[material];
            g_pieces.push_back({node, Memory::Read32(entry + 4), size, material, group});
        }
    }

    const auto lights = [](const Piece& p) { return uint64_t(Memory::Read32(p.node + 0x44)) << 32 | Memory::Read32(p.node + 0x48); };
    std::stable_sort(g_pieces.begin(), g_pieces.end(), [&](const Piece& a, const Piece& b) {
        if (a.group != b.group) return a.group < b.group;
        if (a.node != b.node) { const uint64_t la = lights(a), lb = lights(b); if (la != lb) return la < lb; }
        return a.material < b.material;
    });
    const Piece* last = nullptr;
    for (const Piece& p : g_pieces) {
        const bool box = last == nullptr || (p.node != last->node && lights(p) != lights(*last));
        if (box) SetUpBox(ctx, object, p.node);
        if (box || p.material != last->material) {
            Call(ctx, func_800436AC, kMaterialMan, materials, p.material);
            Call(ctx, func_8003FDF0, kMaterialMan, materials, p.material, 0, 1);
        }
        GX__CallDisplayList_80172f64(p.list, p.size);
        last = &p;
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8002EBC0, map_boxes_8002ebc0, "map_boxes_8002ebc0");
#endif
