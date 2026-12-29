// The map in few, large draws (COctTree::DrawTypeMeshFlag_r).
// The game cuts its maps into boxes and draws the visible ones one by one, each with its lights, its shadows and all its
// materials set up anew. Here the visible boxes are gathered first; solid pieces with the same lights, shadows and material
// then go out together, set up once. See-through pieces depend on what is behind them: they only pass pieces they do not
// touch on the screen, and come last.
#if defined(RECOMP_PROJECT_FFCC)
#include "ffcc_smooth.h"
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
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
void func_80029094(CpuContext*);                        // CMapObj::Draw
void func_80103308(CpuContext*);                        // _GXSetAlphaCompare
void GX__SetZCompLoc_80172858(uint32_t on);
void GX__CallDisplayList_80172f64(uint32_t listAddr, uint32_t nbytes);
}

namespace {
using ::Memory;
constexpr uint32_t kMaterialMan = 0x80268C70u, kCamera = 0x802687A8u, kLights = 0x80268F88u, kMap = 0x80245764u, kMaterialSet = kMap + 0x20000u + 5076u;

struct Piece { uint32_t node, list, size; uint16_t material, group; bool solid; };          // group: pieces of one group may change places
std::vector<Piece> g_pieces;
std::vector<uint32_t> g_nodes;
struct Area { float left, top, right, bottom; bool touches(const Area& o) const { return left < o.right && o.left < right && top < o.bottom && o.top < bottom; } };
struct Batch { uint64_t lights; uint32_t node; uint16_t material; bool solid; Area area; int first, last; };                // pieces set up once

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

float ReadFloat(uint32_t at) { return std::bit_cast<float>(Memory::Read32(at)); }

using Rows = std::array<std::array<float, 4>, 4>;
Rows ReadRows(uint32_t at, int rows) {
    Rows m{}; m[3][3] = 1;
    for (int r = 0; r < rows; ++r) for (int c = 0; c < 4; ++c) m[r][c] = ReadFloat(at + uint32_t(r * 16 + c * 4));
    return m;
}
Rows Times(const Rows& a, const Rows& b) {
    Rows m{};
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) for (int k = 0; k < 4; ++k) m[r][c] += a[r][k] * b[k][c];
    return m;
}

// Where a box is on the screen (-1 to 1), a little generous; everywhere if it reaches behind the camera.
Area OnScreen(const Rows& m, uint32_t node) {
    constexpr float kMargin = 0.01f;
    Area area{1e9f, 1e9f, -1e9f, -1e9f};
    float box[2][3];
    for (uint32_t i = 0; i < 6; ++i) box[i / 3][i % 3] = ReadFloat(node + i * 4);
    for (int corner = 0; corner < 8; ++corner) {
        const float p[4] = {box[corner & 1][0], box[corner >> 1 & 1][1], box[corner >> 2][2], 1};
        float o[4] = {};
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) o[r] += m[r][c] * p[c];
        if (!(o[3] > 1.0f)) return {-1e9f, -1e9f, 1e9f, 1e9f};
        const float x = o[0] / o[3], y = o[1] / o[3];
        area = {std::min(area.left, x), std::min(area.top, y), std::max(area.right, x), std::max(area.bottom, y)};
    }
    return {area.left - kMargin, area.top - kMargin, area.right + kMargin, area.bottom + kMargin};
}

// A good part of the maps is marked to be blended with what is behind it although nothing of it lets anything through: the
// toadstools of Mushroom Forest, all but their roots. What counts is the texture's alpha times that of the corners.
uint32_t Big(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint16_t Half(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

bool ImageIsSolid(const uint8_t* p, uint32_t format, uint32_t width, uint32_t height, uint32_t levels) {
    for (uint32_t level = 0; level < levels; ++level, width = std::max(width / 2, 1u), height = std::max(height / 2, 1u)) {
        if (format == 14) {                                                             // compressed: 8 bytes for 4 x 4
            const uint32_t blocks = ((width + 7) / 8) * ((height + 7) / 8) * 4;
            for (uint32_t i = 0; i < blocks; ++i, p += 8) {
                if (Half(p) > Half(p + 2)) continue;
                const uint32_t picks = Big(p + 4);
                if ((picks & picks >> 1 & 0x55555555u) != 0) return false;
            }
        } else if (format == 6) {                                                       // 4 x 4: alpha and red, then green and blue
            const uint32_t blocks = ((width + 3) / 4) * ((height + 3) / 4);
            for (uint32_t i = 0; i < blocks; ++i, p += 64) for (int k = 0; k < 32; k += 2) if (p[k] != 0xFF) return false;
        } else if (format == 5) {
            const uint32_t count = ((width + 3) / 4) * ((height + 3) / 4) * 16;
            for (uint32_t i = 0; i < count; ++i, p += 2) if ((p[0] & 0x80) == 0 && (p[0] & 0x70) != 0x70) return false;
        } else return format == 4;                                                      // no alpha at all; the others: not looked into
    }
    return true;
}

bool TextureIsSolid(uint32_t texture) {
    const uint32_t image = texture != 0 ? Memory::Read32(texture + 0x78) : 0;
    if (image == 0) return false;
    struct Known { std::array<uint32_t, 13> name; bool solid; };
    static std::unordered_map<uint32_t, Known> known;
    std::array<uint32_t, 13> name{image, Memory::Read32(texture + 0x60), Memory::Read32(texture + 0x64), Memory::Read32(texture + 0x68), Memory::Read8(texture + 0x74)};
    for (uint32_t i = 0; i < 8; ++i) name[5 + i] = Memory::Read32(texture + 8 + i * 4);
    auto [found, fresh] = known.try_emplace(texture);
    if (fresh || found->second.name != name) {
        const uint32_t width = name[2], height = name[3], levels = std::max(name[4], 1u);
        const bool sound = width > 0 && height > 0 && width <= 1024 && height <= 1024 && levels <= 10;
        found->second = {name, sound && ImageIsSolid(static_cast<const uint8_t*>(GuestToHostPtr(image, width * height)), name[1], width, height, levels)};
    }
    return found->second.solid;
}

// The corners of a list: place, normal, colour, one or two texture places, each a number of 16 bits. -1: not laid out like that.
int CornersAreSolid(uint32_t list, uint32_t size, uint32_t colors, uint32_t stride) {
    const uint8_t* p = static_cast<const uint8_t*>(GuestToHostPtr(list, size));
    uint32_t at = 0;
    int solid = 1;
    while (at < size && p[at] != 0) {
        if (p[at] < 0x80 || p[at] >= 0xA8 || at + 3 > size) return -1;
        const uint32_t count = Half(p + at + 1);
        at += 3;
        if (at + count * stride > size) return -1;
        for (uint32_t i = 0; i < count; ++i, at += stride) if (Memory::Read8(colors + Half(p + at + 4) * 4u + 3) != 0xFF) solid = 0;
    }
    for (; at < size; ++at) if (p[at] != 0) return -1;
    return solid;
}

bool PieceIsSolid(uint32_t list, uint32_t size, uint32_t colors) {
    struct Known { uint32_t size, colors, first; int solid; };
    static std::unordered_map<uint32_t, Known> known;
    const uint32_t first = Memory::Read32((list + size / 2) & ~3u);
    auto [found, fresh] = known.try_emplace(list);
    Known& k = found->second;
    if (fresh || k.size != size || k.colors != colors || k.first != first) {
        k = {size, colors, first, CornersAreSolid(list, size, colors, 8)};
        if (k.solid < 0) k.solid = CornersAreSolid(list, size, colors, 10);
    }
    return k.solid == 1;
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

    enum : int8_t { kUnknown = -1, kSeeThrough, kSolid, kMaybe };                      // maybe: it depends on the corners
    static std::vector<int8_t> kinds;
    kinds.assign(kinds.size(), kUnknown);
    g_pieces.clear();
    const uint32_t colors = Memory::Read32(mesh + 0x3C);
    uint16_t group = 0;                                                                 // everything solid is group 0 and goes first
    for (const uint32_t node : g_nodes) {
        const uint32_t first = Memory::Read16(node + 0x3E), count = Memory::Read16(node + 0x3C);
        for (uint32_t entry = lists + first * 16, i = 0; i < count; ++i, entry += 16) {
            const uint32_t size = Memory::Read32(entry), list = Memory::Read32(entry + 4);
            if (size == 0) continue;
            const uint16_t material = Memory::Read16(entry + 8);
            if (material >= kinds.size()) kinds.resize(material + 1, kUnknown);
            if (kinds[material] == kUnknown) {
                const uint32_t m = Call(ctx, func_800287A0, materials + 8, material), steps = Memory::Read32(m + 0x24);
                const uint8_t mode = Memory::Read8(m + 0xA0);
                if (fading) kinds[material] = kSeeThrough;
                else if (mode == 0 || mode == 4) kinds[material] = kSolid;
                else kinds[material] = mode == 1 && (steps & 0x600) == 0 && TextureIsSolid(Memory::Read32(m + 0x3C)) ? kMaybe : kSeeThrough;
            }
            const int8_t kind = kinds[material];
            const bool solid = kind == kSolid || (kind == kMaybe && PieceIsSolid(list, size, colors));
            g_pieces.push_back({node, list, size, material, solid ? uint16_t(0) : ++group, solid});
        }
    }

    const auto lights = [](const Piece& p) { return uint64_t(Memory::Read32(p.node + 0x44)) << 32 | Memory::Read32(p.node + 0x48); };
    std::stable_sort(g_pieces.begin(), g_pieces.end(), [&](const Piece& a, const Piece& b) {
        if (a.group != b.group) return a.group < b.group;
        if (a.node != b.node) { const uint64_t la = lights(a), lb = lights(b); if (la != lb) return la < lb; }
        return a.material < b.material;
    });

    // Each piece goes back past the ones it does not touch, to join an earlier one with the same setup.
    static std::vector<Batch> batches;
    static std::vector<int> next;
    static std::unordered_map<uint32_t, Area> areas;
    batches.clear(); areas.clear(); next.assign(g_pieces.size(), -1);
    const Rows view = Times(Times(ReadRows(kCamera + 0x94, 4), ReadRows(kCamera + 4, 3)), ReadRows(object + 0xB8, 3));
    for (int i = 0; i < int(g_pieces.size()); ++i) {
        const Piece& p = g_pieces[i];
        const uint64_t lit = lights(p);
        const bool fixed = !p.solid;
        auto [found, fresh] = areas.try_emplace(p.node);
        if (fresh) found->second = OnScreen(view, p.node);
        const Area& area = found->second;
        int join = -1, after = int(batches.size()) - 1;
        bool beside = false;                                                              // is there a place beside the same lights?
        for (int b = int(batches.size()) - 1; b >= 0; --b) {
            const Batch& batch = batches[b];
            if (batch.lights == lit) {
                if (batch.material == p.material && batch.solid == p.solid) { join = b; break; }
                if (!beside) { beside = true; after = b; }
            }
            if ((fixed || !batch.solid) && area.touches(batch.area)) break;
        }
        if (join >= 0) {
            Batch& batch = batches[join];
            next[batch.last] = i; batch.last = i;
            batch.area = {std::min(batch.area.left, area.left), std::min(batch.area.top, area.top),
                          std::max(batch.area.right, area.right), std::max(batch.area.bottom, area.bottom)};
        } else batches.insert(batches.begin() + after + 1, {lit, p.node, p.material, !fixed, area, i, i});
    }

    const Batch* last = nullptr;
    for (const Batch& batch : batches) {
        const bool box = last == nullptr || batch.lights != last->lights;
        if (box) SetUpBox(ctx, object, batch.node);
        if (box || batch.material != last->material) {
            Call(ctx, func_800436AC, kMaterialMan, materials, batch.material);
            Call(ctx, func_8003FDF0, kMaterialMan, materials, batch.material, 0, 1);
        }
        for (int i = batch.first; i >= 0; i = next[i]) GX__CallDisplayList_80172f64(g_pieces[i].list, g_pieces[i].size);
        last = &batch;
    }
    static const bool count = std::getenv("WIICOMPILED_STATS") != nullptr;
    if (count) {
        static size_t calls = 0, see = 0, pieces = 0, sets = 0, boxes = 0;
        ++calls; pieces += g_pieces.size(); sets += batches.size();
        for (const Piece& p : g_pieces) see += !p.solid;
        for (size_t b = 0; b < batches.size(); ++b) boxes += b == 0 || batches[b].lights != batches[b - 1].lights;
        if (calls % 6000 == 0) { std::fprintf(stdout, "map: per 10 objects %zu pieces, %zu see-through, %zu materials, %zu boxes\n", pieces / 600, see / 600, sets / 600, boxes / 600); see = pieces = sets = boxes = 0; }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8002EBC0, map_boxes_8002ebc0, "map_boxes_8002ebc0");

// Trees and other things that fade when they are between the camera and the players. For them the game blends every corner of a
// leaf, down to the last hint of it, and each hint hides whatever is drawn behind it later: holes around the leaves. So these
// things wait until the others are drawn, the farthest first, and of each the firm parts come before the soft rest.
namespace {
constexpr uint32_t kMapObjects = kMap + 0x954, kMapObjectSize = 0xF0, kFirm = 0xC0;       // firm: as for the leaves that never fade
enum class Part { kAll, kFirm, kSoft };
Part g_round = Part::kAll;
std::vector<uint32_t> g_treesWaiting;

void DrawPart(CpuContext* ctx, uint32_t object, Part part) {
    g_round = part;
    Call(ctx, func_80029094, object, Memory::Read8(object + 0x15));
    g_round = Part::kAll;
    Memory::Write8(kMaterialMan + 0x205, 0xFF);                                         // the next one sets its blending anew
}

float Distance(uint32_t object) {
    float sum = 0;
    for (uint32_t i = 0; i < 3; ++i) { const float d = ReadFloat(object + 0xC4 + i * 16) - ReadFloat(kCamera + 0xE0 + i * 4); sum += d * d; }
    return sum;
}
} // namespace

extern "C" void map_object_80029094(CpuContext* ctx) {
    if (FfccSmooth::Unseen()) return;
    static const bool original = std::getenv("WIICOMPILED_MAP") != nullptr;
    const uint32_t object = ctx->gpr[3], priority = ctx->gpr[4] & 0xFF, count = Memory::Read16(kMap + 0xC);
    if (original) { func_80029094(ctx); return; }
    if (object == kMapObjects) g_treesWaiting.clear();
    if (Memory::Read8(object + 0x26) != 0 && Memory::Read8(object + 0x27) == 0 && Memory::Read8(object + 0x15) == priority && (Memory::Read8(object + 0x18) & 4) != 0)
        g_treesWaiting.push_back(object);
    else func_80029094(ctx);
    if (object != kMapObjects + (count - 1u) * kMapObjectSize) return;
    std::stable_sort(g_treesWaiting.begin(), g_treesWaiting.end(), [](uint32_t a, uint32_t b) { return Distance(a) > Distance(b); });
    for (const uint32_t waiting : g_treesWaiting) { DrawPart(ctx, waiting, Part::kFirm); DrawPart(ctx, waiting, Part::kSoft); }
    g_treesWaiting.clear();
}
REGISTER_NATIVE_FUNCTION_AS(0x80029094, map_object_80029094, "map_object_80029094");

extern "C" void blend_mode_800436ac(CpuContext* ctx) {
    func_800436AC(ctx);
    if (g_round == Part::kAll) return;
    const bool leaves = Memory::Read8(kMaterialMan + 0x205) == 5;
    if (!leaves && g_round == Part::kFirm) return;                                       // trunks: in the first round only
    if (!leaves) Call(ctx, func_80103308, GX_NEVER, 0, GX_AOP_AND, GX_NEVER, 0);
    else if (g_round == Part::kFirm) Call(ctx, func_80103308, GX_GEQUAL, kFirm, GX_AOP_AND, GX_ALWAYS, 0xFF);
    else Call(ctx, func_80103308, GX_GEQUAL, 1, GX_AOP_AND, GX_LESS, kFirm);
    GX__SetZCompLoc_80172858(0);
}
REGISTER_NATIVE_FUNCTION_AS(0x800436AC, blend_mode_800436ac, "blend_mode_800436ac");
#endif
