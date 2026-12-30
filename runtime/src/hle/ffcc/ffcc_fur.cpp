// Fur in few, large draws (CChara::CModel::DrawFur).
// A furry model is drawn as eight layers of its own shape, each a little further out. The game works out every corner of every
// layer anew and sends them one number at a time, which can be more than half of a picture's work. Here the game's function
// still sets up lights, shadows and materials, but works on a copy of the model whose lists are empty; at the moment a layer's
// hair pattern is loaded, the layer goes out whole: one table of positions, and the model's own list of corners.
#if defined(RECOMP_PROJECT_FFCC)
#include "ffcc_smooth.h"
#include "../gx/gx_internal.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

extern "C" {
void func_800E25E8(CpuContext*);
void GX__CallDisplayList_80172f64(uint32_t listAddr, uint32_t nbytes);
void GX__LoadTexObj_80170f2c(uint32_t object, uint32_t map);
void GX__SetArray_8016e32c(uint32_t attr, uint32_t base, uint32_t stride);
void GX__SetVtxDesc_8016d3a4(uint32_t attr, uint32_t type);
void GxNotifyDisplayListMemoryWrite(uint32_t addr, uint32_t size);
}

namespace {
using ::Memory;
// MEM2: a GameCube game never uses it.
constexpr uint32_t kCopy = 0x97000000u, kCopySize = 0x40000, kLists = 0x97100000u, kListsSize = 0x400000, kPlaces = 0x97500000u, kPlacesSize = 0x400000;
constexpr uint32_t kModelSize = 0x124, kMeshSize = 0x14, kMeshDataSize = 0x64, kLayers = 8;
#if FFCC_JAPAN
constexpr uint32_t kAfterHairLoaded = 0x800E039Cu;
#else
constexpr uint32_t kAfterHairLoaded = 0x800E3074u;
#endif

struct Pair { uint16_t place, direction; };                  // a corner of the skin and the way its hair grows: numbered apart in the model
struct Corners { uint32_t list = 0, size = 0; std::vector<Pair> pairs; std::vector<uint8_t> source; };
CpuContext* g_drawing = nullptr;
uint32_t g_firstList = 0, g_listsUsed = 0, g_places = 0, g_posQuant = 0, g_normQuant = 0;
std::vector<uint32_t> g_sizes;                               // of the lists that are empty in the copy
std::vector<uint32_t> g_listPlaces;                          // where the table of a list is, 0 if not worked out yet
std::unordered_map<uint32_t, Corners> g_corners;             // by the address of the model's list

uint8_t* Host(uint32_t at, uint32_t size) { return static_cast<uint8_t*>(GuestToHostPtr(at, size)); }
uint16_t Half(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

// The model's list for the tables below: without the colours, which fur does not have, and with the pairs numbered.
const Corners& CornersOf(uint32_t data, uint32_t size) {
    const uint8_t* from = Host(data, size);
    Corners& c = g_corners[data];
    if (c.source.size() == size && std::memcmp(c.source.data(), from, size) == 0) return c;
    std::vector<uint8_t> out;
    std::vector<Pair> pairs;
    std::unordered_map<uint32_t, uint32_t> numbers;
    for (uint32_t at = 0; at + 3 <= size;) {
        const uint8_t kind = from[at] & 0xF8;
        const uint32_t count = Half(from + at + 1);
        if ((kind != GX_TRIANGLES && kind != GX_TRIANGLESTRIP) || at + 3 + count * 8 > size) break;
        out.insert(out.end(), {uint8_t(kind | GX_VTXFMT0), from[at + 1], from[at + 2]});
        at += 3;
        for (uint32_t i = 0; i < count; ++i, at += 8) {
            const Pair pair{Half(from + at), Half(from + at + 2)};
            const auto [found, fresh] = numbers.try_emplace(uint32_t(pair.place) << 16 | pair.direction, uint32_t(pairs.size()));
            if (fresh) pairs.push_back(pair);
            out.insert(out.end(), {uint8_t(found->second >> 8), uint8_t(found->second), from[at + 2], from[at + 3]});
            out.insert(out.end(), from + at + 6, from + at + 8);
        }
    }
    out.resize((out.size() + 31) & ~size_t(31));
    const uint32_t room = uint32_t(out.size());
    if (room > kListsSize || pairs.size() > 0xFFFF) return c = {};
    if (g_listsUsed + room > kListsSize) { g_corners.clear(); g_listsUsed = 0; return CornersOf(data, size); }
    const uint32_t list = kLists + g_listsUsed;
    g_listsUsed += room;
    if (room != 0) { std::memcpy(Host(list, room), out.data(), room); GxNotifyDisplayListMemoryWrite(list, room); }
    c.list = list; c.size = room; c.pairs = std::move(pairs); c.source.assign(from, from + size);
    return c;
}

// All corners of all layers of a list; the game's steps between layers are even, so the first call knows them all.
uint32_t FindPlaces(const Corners& c, uint32_t mesh, float length) {
    const uint32_t count = uint32_t(c.pairs.size()), size = count * 12 * kLayers;
    const uint32_t end = kPlaces + (g_places < kPlaces + kPlacesSize / 2 ? kPlacesSize / 2 : kPlacesSize), at = g_places;
    if (count == 0 || at + size > end) return 0;
    g_places += (size + 31) & ~31u;
    const uint8_t *places = Host(Memory::Read32(mesh + 0xC), 6), *directions = Host(Memory::Read32(mesh + 0x10), 6);
    uint8_t* to = Host(at, size);
    const double placeUnit = std::ldexp(1.0, -int(g_posQuant)), directionUnit = std::ldexp(1.0, -int(g_normQuant));
    static std::vector<double> p, d;
    p.resize(count * 3); d.resize(count * 3);
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t k = 0; k < 3; ++k) {
            p[i * 3 + k] = int16_t(Half(places + c.pairs[i].place * 6 + k * 2)) * placeUnit;
            d[i * 3 + k] = int16_t(Half(directions + c.pairs[i].direction * 6 + k * 2)) * directionUnit;
        }
    }
    for (uint32_t layer = 0; layer < kLayers; ++layer) {
        const double out = double(float(layer) * 0.125f * length);
        for (uint32_t i = 0; i < count * 3; ++i, to += 4) {
            const float v = float(d[i] * out + p[i]);
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            bits = __builtin_bswap32(bits);
            std::memcpy(to, &bits, 4);
        }
    }
    return at;
}

// The hair pattern of a layer has just been loaded: everything is set up for it.
void DrawLayer(CpuContext* ctx) {
    const uint32_t layer = ctx->gpr[19], mesh = ctx->gpr[24], entry = ctx->gpr[21];
    const uint32_t list = (entry - g_firstList) / 12;
    if (layer >= kLayers || list >= g_sizes.size()) return;
    const Corners& c = CornersOf(Memory::Read32(entry + 4), g_sizes[list]);
    if (c.size == 0) return;
    uint32_t& places = g_listPlaces[list];
    if (places == 0) places = FindPlaces(c, mesh, float(ctx->fpr[28].d));
    if (places == 0) return;
    GX__SetVtxDesc_8016d3a4(GX_VA_POS, GX_INDEX16);
    GX__SetArray_8016e32c(GX_VA_POS, places + layer * uint32_t(c.pairs.size()) * 12, 12);
    GX__CallDisplayList_80172f64(c.list, c.size);
    GX__SetVtxDesc_8016d3a4(GX_VA_POS, GX_DIRECT);
}

// A copy of the model that differs only in its lists being empty. False if it does not fit.
bool CopyModel(uint32_t model) {
    const uint32_t data = Memory::Read32(model + 0xA4), meshes = Memory::Read32(model + 0xAC), count = Memory::Read32(data + 0xC);
    uint32_t lists = 0;
    for (uint32_t i = 0; i < count; ++i) lists += Memory::Read32(Memory::Read32(meshes + i * kMeshSize + 8) + 0x4C);
    const uint32_t copies = kCopy + kModelSize;
    const uint32_t copiedData = copies + count * kMeshSize;
    g_firstList = copiedData + count * kMeshDataSize;
    if (count == 0 || g_firstList + lists * 12 > kCopy + kCopySize) return false;

    std::memcpy(Host(kCopy, kModelSize), Host(model, kModelSize), kModelSize);
    Memory::Write32(kCopy + 0xAC, copies);
    std::memcpy(Host(copies, count * kMeshSize), Host(meshes, count * kMeshSize), count * kMeshSize);
    g_sizes.clear();
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t from = Memory::Read32(meshes + i * kMeshSize + 8), to = copiedData + i * kMeshDataSize;
        const uint32_t n = Memory::Read32(from + 0x4C), at = g_firstList + uint32_t(g_sizes.size()) * 12;
        std::memcpy(Host(to, kMeshDataSize), Host(from, kMeshDataSize), kMeshDataSize);
        Memory::Write32(copies + i * kMeshSize + 8, to);
        Memory::Write32(to + 0x50, at);
        if (n != 0) std::memcpy(Host(at, n * 12), Host(Memory::Read32(from + 0x50), n * 12), n * 12);
        for (uint32_t k = 0; k < n; ++k) { g_sizes.push_back(Memory::Read32(at + k * 12)); Memory::Write32(at + k * 12, 0); }
    }
    g_listPlaces.assign(g_sizes.size(), 0);
    g_posQuant = Memory::Read32(data + 0x34) & 63; g_normQuant = Memory::Read32(data + 0x38) & 63;
    static bool second = false;                              // never the same place twice in a row: tables are told apart by it
    second = !second;
    g_places = kPlaces + (second ? kPlacesSize / 2 : 0);
    return true;
}
} // namespace

extern "C" void fur_800e25e8(CpuContext* ctx) {
    static const bool original = std::getenv("WIICOMPILED_FUR") != nullptr;             // =original, to compare
    static bool touched = false;
    if (!touched) { touched = true; for (uint32_t at = kCopy; at < kPlaces + kPlacesSize; at += 4096) Memory::Write32(at, 0); }
    if (FfccSmooth::Unseen()) return;
    const uint32_t model = ctx->gpr[3];
    if (original || (Memory::Read8(model + 0x10C) & 0x40) == 0 || !CopyModel(model)) { func_800E25E8(ctx); return; }
    ctx->gpr[3] = kCopy;
    g_drawing = ctx;
    func_800E25E8(ctx);
    g_drawing = nullptr;
}
REGISTER_NATIVE_FUNCTION_AS(0x800E25E8, fur_800e25e8, "fur_800e25e8");

extern "C" void load_texture_801a43c0(CpuContext* ctx) {
    const bool pattern = g_drawing == ctx && ctx->lr == kAfterHairLoaded;
    GX__LoadTexObj_80170f2c(ctx->gpr[3], ctx->gpr[4]);
    if (pattern) DrawLayer(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801A43C0, load_texture_801a43c0, "load_texture_801a43c0");
#endif
