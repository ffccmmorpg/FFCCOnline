#include "online_slots.h"

#include "../ffcc_smooth.h"
#include "abi_bridge.h"
#include "memory.h"
#include "online_draw.h"
#include "online_make.h"

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccOnline {
namespace SlotsCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, src/wm_menu.cpp and include/ffcc/p_menu.h.
constexpr uint32_t kMenu = 0x802EA1C0u, kMode = kMenu + 0x740, kStateAt = kMenu + 0x82C, kRingsAt = kMenu + 0x828;
constexpr uint32_t kStand = 0x800F2B00u, kDraw = 0x800F98BCu, kModel = 0x800EEB1Cu, kLoadInit = 0x800A29DCu;     // CalcChara, DrawCMakeMenu, ChgModel
constexpr uint32_t kWorks = 0x8021EEC0u + 0x13F0, kWorkSize = 0xC30;
constexpr uint32_t kStateSize = 0x48, kRingsSize = 0x40;
constexpr uint32_t kMainState = 0x10, kMenuMode = 0x1C;          // WmWorldState
constexpr uint8_t kPartyPage = 4;                                // a page without words of its own in the help bar

using Looks = std::array<int, 3>;
const Looks kEmpty{-1, -1, -1};
std::array<Looks, 8> g_stands;
std::array<std::string, 8> g_names;
std::array<uint8_t, kStateSize> g_page;         // the page's own state; the title's menus keep theirs in the same place
bool g_slotsOpen = false;

template <size_t N> std::array<uint8_t, N> Exchange(uint32_t at, const std::array<uint8_t, N>& with) {
    std::array<uint8_t, N> was;
    for (uint32_t i = 0; i < N; ++i) { was[i] = Mem::Read8(at + i); Mem::Write8(at + i, with[i]); }
    return was;
}
void Stand(CpuContext* ctx, uint32_t place, const Looks& who) {
    g_stands[place] = who;
    GameCall(ctx, kModel, kMenu, place, uint32_t(who[0]), uint32_t(who[1]), uint32_t(who[2]));
}
void Fill(CpuContext* ctx, const SlotsOrder& order) {
    for (uint32_t i = 0; i < 8; ++i) {
        const auto& c = order.who[i];
        const Looks looks = c ? Looks{c->tribe, c->look, c->gender} : kEmpty;
        const std::string name = c ? c->name : std::string();
        if (g_slotsOpen && looks == g_stands[i] && name == g_names[i]) continue;
        const uint32_t work = kWorks + i * kWorkSize;
        if (c) MakeCharacter(ctx, *c, i);
        else { GameCall(ctx, kLoadInit, work); Mem::Write32(work + 0x3A4, 0); }
        g_names[i] = name;
        if (!g_slotsOpen || looks != g_stands[i]) Stand(ctx, i, looks);
    }
}

} // namespace SlotsCode

void SlotsFrame(CpuContext* ctx) {
    using namespace SlotsCode;
    const bool between = FfccSmooth::Drawing();
    const SlotsOrder order = SlotsWanted();
    const uint32_t state = Mem::Read32(kStateAt), rings = Mem::Read32(kRingsAt);
    const auto valid = [](uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; };
    const bool here = Mem::Read32(kMode) == 1 && valid(state) && valid(rings);
    if (!order.wanted || !here) {
        if (between || !g_slotsOpen) return;
        g_slotsOpen = false;
        if (here) for (uint32_t i = 0; i < 8; ++i) if (g_stands[i] != kEmpty) Stand(ctx, i, kEmpty);
        return;
    }
    if (!g_slotsOpen) {
        if (between) return;
        g_page.fill(0);
        g_page[kMainState + 1] = 1;                  // it fades in
        g_page[kMenuMode + 1] = kPartyPage;
    }
    if (!between) { Fill(ctx, order); g_slotsOpen = true; }

    std::array<uint8_t, kRingsSize> ringsNow{};      // WmCharaSelectEntry for each player
    for (size_t i = 0; i < 4; ++i) {
        const int place = order.at[i];
        if (place < 0) continue;
        uint8_t* ring = &ringsNow[i * 0x10];
        ring[5] = ring[7] = uint8_t(place);
        ring[0xA] = int(i) != order.player;          // decided
        ring[0xD] = 1;
    }
    const auto stateBefore = Exchange(state, g_page);
    const auto ringsBefore = Exchange(rings, ringsNow);
    if (!between) GameCall(ctx, kStand, kMenu);
    GameCall(ctx, kDraw, kMenu);
    Exchange(rings, ringsBefore);
    const auto pageNow = Exchange(state, stateBefore);
    if (!between) g_page = pageNow;
    DrawOverSlots(ctx);
}

} // namespace FfccOnline

#endif // RECOMP_PROJECT_FFCC
