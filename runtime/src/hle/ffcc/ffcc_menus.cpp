#include "ffcc_menus.h"
#include "ffcc_rate.h"
#include "ffcc_wide.h"

#include "online/online_looks.h"
#include "online/online_draw.h"
#include "online/online_people.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_80149E5C(CpuContext* ctx);   // CMenuPcs::calcSingleMenu
extern "C" void func_80149534(CpuContext* ctx);   // CMenuPcs::drawSingleMenu
extern "C" void func_80052128(CpuContext* ctx);   // CPartPcs::LoadMenuPdt
extern "C" void func_80052100(CpuContext* ctx);   // CPartPcs::ReleasePdt
extern "C" void func_80096800(CpuContext* ctx);   // CMenuPcs::changeMode

namespace {
using namespace FfccOnline;
using Mem = ::Memory;

// Game addresses (PAL, FFCC-Decomp config/GCCP01/symbols.txt and include/ffcc).
constexpr uint32_t kMenuPcs = 0x802EA1C0u, kGame = 0x8021EEC0u, kGraphic = 0x80230E48u, kSystem = 0x80244340u, kSound = 0x802F26D4u;
constexpr uint32_t kPads = 0x80244140u + 4, kPadSize = 0x54, kDebugFlags = 0x80306708u + 4;
constexpr uint32_t kOnePlayer = kGame + 8, kMenuFlag = kGame + 8 + 0x13D3, kGamePaused = kGame + 8 + 0x13D4;
constexpr uint32_t kPartyObjects = kGame + 0xC5B0, kPartyWork = kGame + 0xC5C0;
constexpr uint32_t kTempStage = kGraphic + 8, kTempBuffer = kGraphic + 0x71E8, kStep = kSystem + 0x1254;
constexpr uint32_t kMode = kMenuPcs + 0x740, kTab = kMenuPcs + 0x864, kPhase = kMenuPcs + 0x866, kFade = kMenuPcs + 0x850, kReady = kMenuPcs + 0x85A, kShopMenu = kMenuPcs + 0x878;
constexpr uint32_t kShown = 0x80299F60u + 0x12A0;               // bit 0 clear: a scene plays
constexpr uint32_t kHasShop = 0x8032EEC0u, kForcedTab = 0x8032EEC4u;
constexpr uint32_t kRequest = 0xBE0;                       // CCaravanWork: 1 shop, 2 smith
constexpr uint32_t kCreateMenu = 0x8014A7CCu, kPauseAllSe = 0x800C50C8u;
constexpr uint16_t kY = 0x800, kStart = 0x1000;

// What the menu keeps in the game's memory between frames; every player has their own copy.
struct Range { uint32_t at, size; };
constexpr Range kOwn[] = {
    {kMenuPcs + 0xF0, 8},                                  // the memory it loads into
    {kMenuPcs + 0x108, 4},                                 // its font
    {kMenuPcs + 0x15C, 12}, {kMenuPcs + 0x20C, 0x100},     // its pictures
    {kMenuPcs + 0x774, 4}, {kMenuPcs + 0x814, 4},          // the character shown in it
    {kMenuPcs + 0x82C, 0x50},
    {0x8030B630u, 0x4D8}, {0x8032EEB8u, 0x50},             // variables of its source files
};
constexpr uint32_t OwnSize() { uint32_t n = 0; for (const Range& r : kOwn) n += r.size; return n; }

// MEM2 is untouched by a GameCube game; online_people.cpp has 0x91000000 - 0x94080000.
constexpr uint32_t kMenuMemory = 0x94800000u, kPicturesSize = 0x300000u, kWorkSize = 0x500000u, kEach = kPicturesSize + kWorkSize;
constexpr uint32_t kLetters = kMenuMemory + 4 * kEach, kLettersSize = 0x2800;
// Models keep their moved points in a pool that is emptied once per frame, but not while the game stands still.
constexpr uint32_t kChara = 0x802E78E0u, kPoseIndex = kChara + 0x2060, kPoseBuffers = kChara + 0x2064;
constexpr uint32_t kShopMemory = 0x97000000u, kShopSize = 0x300000u;
constexpr uint32_t kPoses = kLetters + 4 * kLettersSize + 0x6000, kPosesSize = 0x58000;

enum class State { Closed, Wanted, Open, Leaving };
struct Player {
    State state = State::Closed;
    int tab = -1;                          // the page asked for; -1: where it was left
    uint32_t work = 0;                     // the character's CCaravanWork
    bool created = false;
    uint32_t tempBuffer = 0;
    std::array<uint32_t, OwnSize() / 4> own{};
    std::array<uint32_t, kPadSize / 4> pad{};
    uint16_t stick = 0;
    int held = 0;
    bool poses = false;                    // which half of its pool this frame fills
    uint8_t linkMode = 0;
    bool inStory = false;                  // it was opened in the scene that plays now
};
Player g_players[4];
int g_current = -1;                        // whose menu is running
bool g_paused = false, g_masked = false;
std::array<uint32_t, OwnSize() / 4> g_untouched{};
bool g_prepared = false;

bool InStory() { return (Mem::Read32(kShown) & 1) == 0; }
bool Ram(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

void Exchange(uint32_t a, uint32_t b, uint32_t size) {
    if (a == b) return;
    for (uint32_t i = 0; i < size; i += 4) { const uint32_t x = Mem::Read32(a + i), y = Mem::Read32(b + i); Mem::Write32(a + i, y); Mem::Write32(b + i, x); }
}

// CMemory::CStage::initBlock and CreateStage, outside the game's own memory map.
constexpr uint32_t kStageHead = 0x140;
uint32_t MakeStage(uint32_t base, uint32_t size) {
    const uint32_t top = base + kStageHead, bottom = base + size;
    for (uint32_t i = 0; i < kStageHead; i += 4) Mem::Write32(base + i, 0);
    const uint32_t first = top + 0x40, tail = bottom - 0x40;
    for (const uint32_t block : {top, first, tail}) for (uint32_t i = 0; i < 0x40; i += 4) Mem::Write32(block + i, 0);
    Mem::Write32(base + 8, top); Mem::Write32(base + 0xC, bottom);
    PutString(base + 0x10, "PlayerMenu", 16);
    Mem::Write32(base + 0x110, top); Mem::Write32(base + 0x114, tail);
    Mem::Write32(base + 0x128, 0xFFFFFFFFu);
    Mem::Write8(top + 2, 5); Mem::Write32(top + 8, first);
    Mem::Write16(first, 0x4B41); Mem::Write32(first + 4, top); Mem::Write32(first + 8, tail);
    Mem::Write32(first + 0x10, tail - (first + 0x40)); Mem::Write16(first + 0x3E, 0x4D49);
    Mem::Write8(tail + 2, 6); Mem::Write32(tail + 4, first);
    return base;
}
uint32_t PicturesStage(uint32_t i) { return kMenuMemory + i * kEach; }
uint32_t WorkStage(uint32_t i) { return kMenuMemory + i * kEach + kPicturesSize; }

// Puts player i where the game looks for player 1, and back again.
class AsFirst {
public:
    AsFirst(CpuContext* ctx, uint32_t i) : m_ctx(ctx), m_i(i), m_p(g_players[i]), m_registers(std::make_unique<CpuContext>(*ctx)) {
        ctx->gpr[1] = (ctx->gpr[1] - 0x800) & ~0x1Fu;
        m_onePlayer = Mem::Read8(kOnePlayer); m_flag = Mem::Read8(kMenuFlag); m_gamePaused = Mem::Read8(kGamePaused);
        m_stage = Mem::Read32(kTempStage); m_buffer = Mem::Read32(kTempBuffer);
        m_work = Mem::Read32(kPartyWork); m_object = Mem::Read32(kPartyObjects);
        Swap();
        Exchange(kMenuPcs + 0x10C, kMenuPcs + 0x10C + i * 4, 4);       // the hearts of this player
        for (uint32_t at = 0; at < kPadSize; at += 4) m_pad[at / 4] = Mem::Read32(kPads + at);
        for (uint32_t at = 0; at < kPadSize; at += 4) Mem::Write32(kPads + at, m_p.pad[at / 4]);
        Mem::Write32(kTempStage, WorkStage(i)); Mem::Write32(kTempBuffer, m_p.tempBuffer);
        m_pool = kPoseBuffers + (Mem::Read32(kPoseIndex) & 1) * 8; m_poolUsed = Mem::Read32(m_pool); m_poolAt = Mem::Read32(m_pool + 4);
        Mem::Write32(m_pool, 0); Mem::Write32(m_pool + 4, kPoses + (i * 2 + m_p.poses) * kPosesSize);
        Mem::Write32(kPartyWork, m_p.work); Mem::Write32(kPartyObjects, Mem::Read32(kPartyObjects + i * 4));
        Mem::Write8(kOnePlayer, 1); Mem::Write8(kMenuFlag, 1); Mem::Write8(kGamePaused, 1);
        g_current = int(i);
    }
    ~AsFirst() {
        g_current = -1;
        Mem::Write32(m_pool, m_poolUsed); Mem::Write32(m_pool + 4, m_poolAt);
        m_p.tempBuffer = Mem::Read32(kTempBuffer);
        Mem::Write8(kOnePlayer, m_onePlayer); Mem::Write8(kMenuFlag, m_flag); Mem::Write8(kGamePaused, m_gamePaused);
        Mem::Write32(kTempStage, m_stage); Mem::Write32(kTempBuffer, m_buffer);
        Mem::Write32(kPartyWork, m_work); Mem::Write32(kPartyObjects, m_object);
        for (uint32_t at = 0; at < kPadSize; at += 4) Mem::Write32(kPads + at, m_pad[at / 4]);
        Exchange(kMenuPcs + 0x10C, kMenuPcs + 0x10C + m_i * 4, 4);
        Swap();
        *m_ctx = *m_registers;
    }
    AsFirst(const AsFirst&) = delete;
    AsFirst& operator=(const AsFirst&) = delete;
private:
    void Swap() {
        size_t n = 0;
        for (const Range& r : kOwn) for (uint32_t i = 0; i < r.size; i += 4) { const uint32_t x = Mem::Read32(r.at + i); Mem::Write32(r.at + i, m_p.own[n]); m_p.own[n++] = x; }
    }
    CpuContext* m_ctx;
    uint32_t m_i;
    Player& m_p;
    std::unique_ptr<CpuContext> m_registers;
    uint8_t m_onePlayer, m_flag, m_gamePaused;
    uint32_t m_stage, m_buffer, m_work, m_object, m_pool, m_poolUsed, m_poolAt;
    std::array<uint32_t, kPadSize / 4> m_pad{};
};

// Players on this PC; the moogle has the second place when one plays alone.
int PlayersHere() {
    if (Mem::Read8(kOnePlayer)) return 1;
    int here = 0;
    for (uint32_t i = 0; i < 4; ++i) here += Ram(Mem::Read32(kPartyObjects + i * 4)) && Ram(Mem::Read32(kPartyWork + i * 4));
    return here;
}
// The only player here needs no quarter. But when friends begin a scene and the game goes on, it must not be hidden.
bool Whole(uint32_t i) { return PlayersHere() <= 1 && (g_paused || !InStory() || g_players[i].inStory); }

void Start(CpuContext* ctx, uint32_t i) {
    Player& p = g_players[i];
    p.work = Mem::Read32(kPartyWork + i * 4);
    if (!Ram(p.work) || Mem::Read32(kMode) != 0) { p.state = State::Closed; p.tab = -1; return; }
    if (!g_prepared) {
        g_prepared = true;
        size_t n = 0;
        for (const Range& r : kOwn) for (uint32_t at = 0; at < r.size; at += 4) g_untouched[n++] = r.at >= 0x8030B000u ? Mem::Read32(r.at + at) : 0;
        for (uint32_t at = 0; at < 4 * kLettersSize; at += 4) Mem::Write32(kLetters + at, 0);
    }
    if (!p.created) {
        p.created = true;
        p.own = g_untouched;
        MakeStage(PicturesStage(i), kPicturesSize);
        MakeStage(WorkStage(i), kWorkSize);
        const AsFirst swapped(ctx, i);
        Mem::Write32(kMenuPcs + 0xF0, PicturesStage(i));
        Mem::Write8(kMenuPcs + 0x859, 1);                  // it has its memory: do not look for more
        GameCall(ctx, kCreateMenu, kMenuPcs);
    }
    if (p.tab >= 0) { const AsFirst swapped(ctx, i); Mem::Write16(kTab, uint16_t(p.tab)); }
    p.tab = -1;
    p.state = State::Open;
    p.inStory = InStory();
    RT_LOG(RT_TAG_OS) << "menus: player " << i + 1 << " opens" << std::endl;
}

void Closed(uint32_t i) {
    g_players[i].state = State::Closed;
    RT_LOG(RT_TAG_OS) << "menus: player " << i + 1 << " closes" << std::endl;
}

void Calc(CpuContext* ctx, uint32_t i) {
    g_players[i].poses = !g_players[i].poses;
    const AsFirst swapped(ctx, i);
    ctx->gpr[3] = kMenuPcs;
    func_80149E5C(ctx);
}

// The game ends its menu while drawing it. With `end`, right now.
void DrawOne(CpuContext* ctx, uint32_t i, bool end) {
    bool closed = false;
    const int where = end ? int(i) + 4 : Whole(i) ? -1 : int(i);         // before the game believes that one plays alone
    {
        const AsFirst swapped(ctx, i);
        if (end) {
            if (Mem::Read8(kReady) == 0) closed = true;                                  // never came as far as a first frame
            else { Mem::Write32(kHasShop, 1); if (const uint32_t fade = Mem::Read32(kFade)) Mem::Write16(fade + 6, 1); }
        }
        if (!closed) {
            FfccSetQuarter(where);
            ctx->gpr[3] = kMenuPcs;
            func_80149534(ctx);
            FfccSetQuarter(-1);
            closed = Mem::Read8(kMenuFlag) == 0;
        }
    }
    if (closed && !FfccSmooth::Drawing()) Closed(i);
}

void Leave(CpuContext* ctx, uint32_t i) {
    if (g_players[i].state == State::Wanted) { g_players[i].state = State::Closed; return; }
    if (g_players[i].state == State::Closed) return;
    const uint32_t work = g_players[i].work;
    {
        // Out of a shop before its keeper has been answered: what the shop does when it is left (CShopMenu::Destroy).
        const bool present = Mem::Read32(kPartyWork + i * 4) == work && Ram(Mem::Read32(kPartyObjects + i * 4));
        const AsFirst swapped(ctx, i);
        if (const uint32_t shop = Mem::Read32(kShopMenu); Ram(shop) && Mem::Read8(kReady)) {
            GameCall(ctx, 0x80052100, 0x80273934, Mem::Read32(shop + 0x18));                       // ReleasePdt
            if (present) { ctx->gpr[8] = 0; GameCall(ctx, 0x800A05B8, work, 0, 0, 0, 0); }     // CallShop: closed
            GameCall(ctx, 0x8001FC24, shop);                                                       // operator delete
            Mem::Write32(kShopMenu, 0);
        }
    }
    const uint8_t request = Mem::Read8(work + kRequest);
    Mem::Write8(work + kRequest, 0);
    DrawOne(ctx, i, true);
    Mem::Write8(work + kRequest, request);
    if (g_players[i].state != State::Closed) Closed(i);
}

// CGPartyObj::menu and canPlayerGoMenu
enum class May { No, Refused, Yes };
May MayOpen(uint32_t i) {
    const uint32_t object = Mem::Read32(kPartyObjects + i * 4);
    if (i && Mem::Read8(kOnePlayer)) return May::No;                        // the moogle has the second place
    if (Mem::Read32(kMode) != 0 || !Ram(object) || !Ram(Mem::Read32(kPartyWork + i * 4)) || !(Mem::Read8(object + 0x6B8) & 8)) return May::No;
    const uint32_t work = Mem::Read32(object + 0x58);
    const bool ready = (Mem::Read8(object + 0x9A) & 0x80) && ((Mem::Read8(object + 0x9B) & 0x80) || (Mem::Read16(object + 0x6F4) & 6)) &&
                       (Mem::Read8(object + 0x63C) & 0x80) && Ram(work) && Mem::Read16(work + 0x1C) != 0;
    return ready ? May::Yes : May::Refused;
}

// Whoever is the only one here may join ("fuse") spells in the command list; the original keeps that for one player, because
// several combine theirs by casting together. With somebody else around, on this PC or another, joined spells come apart.
bool g_mayJoin[4] = {true, true, true, true};
void JoinedSpells(CpuContext* ctx, bool alone) {
    constexpr uint32_t kJoined = 0x214, kSlots = 0xBAA, kDoing = 0x520;       // CCaravanWork (0: not joined, -1: goes with the one before)
    if (Mem::Read32(kMode) != 0) return;
    const bool may = alone && PlayersHere() == 1;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t object = Mem::Read32(kPartyObjects + i * 4), work = Mem::Read32(kPartyWork + i * 4);
        if (!Ram(object) || !Ram(work) || g_players[i].state != State::Closed) continue;      // an open menu keeps to one rule
        g_mayJoin[i] = may;
        const uint32_t doing = Mem::Read32(object + kDoing);
        if (may || doing == 2 || doing == 6) continue;                      // not in the middle of a spell
        const uint32_t slots = std::min<uint32_t>(Mem::Read16(work + kSlots), 8);
        const auto joined = [&](uint32_t n) { return int16_t(Mem::Read16(work + kJoined + n * 2)); };
        bool any = false;
        for (uint32_t n = 0; n < slots; ++n) {
            if (joined(n) <= 0) continue;
            uint32_t count = 1;
            while (n + count < slots && joined(n + count) == -1) ++count;
            const auto registers = std::make_unique<CpuContext>(*ctx);
            ctx->gpr[1] = (ctx->gpr[1] - 0x400) & ~0x1Fu;
            const uint8_t one = Mem::Read8(kOnePlayer);
            Mem::Write8(kOnePlayer, 1);
            GameCall(ctx, 0x8009EA48, work, n, count);                      // UnuniteComList
            Mem::Write8(kOnePlayer, one);
            *ctx = *registers;
            any = true;
        }
        if (any) FfccOnline::ShowNotice("Fused spells come apart with others around. Cast them together!", 6);
    }
}

// In a dungeon everybody has a goal of their own that earns extra points; the handheld kept it from the others.
std::string Goal(uint32_t i) {
    if (Mem::Read8(kOnePlayer) != 0 || int16_t(Mem::Read16(kGame + 8 + 0x13CC)) >= 0xE) return "";
    const uint32_t names = Mem::Read32(kGame + 0xCC38 + 0x14D4 + 0x6C + 7 * 12 + 4);
    if (!Ram(names)) return "";
    std::string out;
    for (uint32_t half = 0; half < 2; ++half) {
        const uint32_t text = Mem::Read32(names + (Mem::Read8(g_players[i].work + 0xBA4) * 2u + half) * 4);
        if (!Ram(text)) return "";
        if (half && !out.empty()) out += ": ";
        bool any = false;
        for (uint32_t n = 0; n < 60; ++n) if (const char c = char(Mem::Read8(text + n))) { out += c >= 32 ? c : ' '; any |= c > 32; } else break;
        if (half && !any) return "";              // none given yet
    }
    return out;
}

uint32_t Pad(uint32_t i) { return kPads + i * kPadSize; }
void SwallowPress(uint32_t i, uint16_t buttons) {
    for (const uint32_t pad : {Pad(i), Pad(4)}) for (const uint32_t at : {4u, 0x10u}) Mem::Write16(pad + at, uint16_t(Mem::Read16(pad + at) & ~buttons));
}

// The menu is steered with the cross and closed with Y; let the stick and Start do the same.
void StickAsCross(Player& p) {
    const auto half = [&](uint32_t at) { return uint16_t(p.pad[at / 4] >> (at & 2 ? 0 : 16)); };
    const auto set = [&](uint32_t at, uint16_t v) { uint32_t& w = p.pad[at / 4]; w = at & 2 ? (w & 0xFFFF0000u) | v : (w & 0xFFFFu) | uint32_t(v) << 16; };
    const int8_t x = int8_t(half(0x14) >> 8), y = int8_t(half(0x14));
    const uint16_t now = uint16_t((x < -40 ? 1 : x > 40 ? 2 : 0) | (y < -40 ? 4 : y > 40 ? 8 : 0));
    p.held = now && now == p.stick ? p.held + 1 : 0;
    const uint16_t pressed = uint16_t(now & ~p.stick & ~half(0));
    const uint16_t repeats = p.held >= 16 && p.held % 2 == 0 ? now : 0;
    p.stick = now;
    set(0, uint16_t(half(0) | now)); set(4, uint16_t(half(4) | pressed | (half(4) & kStart ? kY : 0))); set(0x10, uint16_t(half(0x10) | pressed | repeats));
}

// A player in a menu does nothing in the world.
void MaskPads() {
    bool any = false;
    for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t at = 0; at < kPadSize; at += 4) g_players[i].pad[at / 4] = Mem::Read32(Pad(i) + at);
        StickAsCross(g_players[i]);
        any |= FfccMenus::Open(i);
    }
    g_masked = any;
    if (!any) return;
    for (uint32_t i = 0; i < 4; ++i) {
        if (!FfccMenus::Open(i)) continue;
        for (uint32_t at = 0; at < 0x34; at += 2) Mem::Write16(Pad(i) + at, 0);
    }
    for (uint32_t at = 0; at < 0x12; at += 2) {            // the game's merged controller: everybody else
        uint16_t all = 0;
        for (uint32_t i = 0; i < 4; ++i) all |= Mem::Read16(Pad(i) + at);
        Mem::Write16(Pad(4) + at, all);
    }
    for (uint32_t at = 0x12; at < 0x30; at += 2) Mem::Write16(Pad(4) + at, 0);
}

void Pause(CpuContext* ctx, bool pause) {
    if (pause == g_paused) return;
    if (pause && Mem::Read32(kStep) != 0) return;          // paused already, by Start
    g_paused = pause;
    Mem::Write32(kStep, pause ? 2 : 0);
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    GameCall(ctx, kPauseAllSe, kSound, pause ? 1 : 0);
    *ctx = *registers;
    RT_LOG(RT_TAG_OS) << "menus: the game " << (pause ? "stands still" : "goes on") << std::endl;
}

void Want(uint32_t i, int tab = -1) {
    if (i > 3) return;
    if (tab >= 0) g_players[i].tab = tab;
    if (g_players[i].state == State::Closed) g_players[i].state = State::Wanted;
}
void Unwant(uint32_t i) {
    if (i > 3) return;
    if (g_players[i].state == State::Wanted) g_players[i].state = State::Closed;
    if (g_players[i].state == State::Open) g_players[i].state = State::Leaving;
}
} // namespace

namespace FfccMenus {

Rgb PlayerColor(uint32_t player) {
    static constexpr Rgb colors[4] = {{0x58, 0x48, 0xD8}, {0xD8, 0x38, 0x28}, {0x38, 0xB8, 0x58}, {0xD8, 0xB0, 0x30}};
    return colors[player & 3];
}

bool Open(uint32_t player) { return player < 4 && g_players[player].state != State::Closed; }
bool AnyOpen() { return Open(0) || Open(1) || Open(2) || Open(3); }
void Close(uint32_t player) { Unwant(player); }
bool Paused() { return g_paused; }
bool WholeScreen() {
    for (uint32_t i = 0; i < 4; ++i) if (g_players[i].state == State::Open && Whole(i)) return true;
    return false;
}

void RestorePads() {
    if (!std::exchange(g_masked, false)) return;
    for (uint32_t i = 0; i < 4; ++i) for (uint32_t at = 0; at < kPadSize; at += 4) Mem::Write32(Pad(i) + at, g_players[i].pad[at / 4]);
}

void Frame(CpuContext* ctx, bool friendsInMenus, bool alone) {
    if (Mem::Read8(kMenuFlag)) {                           // a script or the game itself opens player 1's menu
        Mem::Write8(kMenuFlag, 0);
        Want(0);
    }
    const bool stopped = Mem::Read32(kStep) == 2 && !g_paused;       // Start's own pause
    for (uint32_t i = 0; i < 4 && !stopped; ++i) {
        const uint16_t pressed = uint16_t(Mem::Read16(Pad(i) + 4) & (kY | kStart));
        if (!pressed || g_players[i].state != State::Closed) continue;
        const May may = MayOpen(i);
        if (may == May::No) continue;
        if (may == May::Yes) Want(i);
        else {
            const auto registers = std::make_unique<CpuContext>(*ctx);
            ctx->gpr[1] -= 0x400;
            PlaySound(ctx, 4);
            *ctx = *registers;
        }
        SwallowPress(i, pressed);
    }
    JoinedSpells(ctx, alone);
    // Start stops this PC only: not with friends around, but what stands still already can go on. Nor does it end a menu's pause.
    if (!stopped && (!alone || g_paused)) for (uint32_t i = 0; i < 4; ++i) if (!Open(i)) SwallowPress(i, kStart);
    MaskPads();
    for (uint32_t i = 0; i < 4; ++i) {
        Player& p = g_players[i];
        // Scripts tell the handhelds which buttons count and wait until they know.
        if (const uint32_t work = Mem::Read32(kPartyWork + i * 4); Ram(work)) Mem::Write32(work + 0x8A0, 1);
        if (!InStory()) p.inStory = false;
        if (p.state == State::Wanted) Start(ctx, i);
        if (p.state == State::Open && Mem::Read32(kPartyWork + i * 4) != p.work) p.state = State::Leaving;
        if (p.state == State::Leaving) Leave(ctx, i);
        if (p.state == State::Open) Calc(ctx, i);
    }
    Pause(ctx, (AnyOpen() || FfccOnline::LooksHold()) && (alone || friendsInMenus));
}

void Draw(CpuContext* ctx) {
    if (!AnyOpen()) return;
    for (uint32_t i = 0; i < 4; ++i) if (g_players[i].state == State::Open) DrawOne(ctx, i, false);
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    Painter paint(ctx);
    paint.Text(-200, -200, " ", kCream, 0.6f);             // the menu leaves its font in another mode; measure in ours
    const bool still = g_paused || Mem::Read32(kStep) != 0;
    // Whether the world goes on meanwhile, in a box of its own from `x` on, or up to there. Returns how wide it is.
    const auto status = [&](float x, float y, float h, float size, const std::string& words, bool upTo) {
        const float w = paint.Width(words, size) + 16, left = upTo ? x - w : x;
        paint.Image(-1, left, y, w, h, 0, 0, 1, 1, 0.9f, still ? 0x282420 : 0xC04810);
        paint.Line(left + w / 2, y + h / 2, words, kCream, size, 0.5f);
        return w;
    };
    for (uint32_t i = 0; i < 4; ++i) {
        if (g_players[i].state != State::Open) continue;
        if (Whole(i)) {                                    // the name stands in the menu; the right end is for the caravan's options
            const float w = status(32, 422, 24, 0.75f, still ? "Game paused" : "Game not paused", false);
            const std::string goal = Goal(i);
            const float at = 32 + w + 10, room = 440 - at;
            if (!goal.empty()) paint.Line(at, 434, goal, kGold, std::min(0.6f, 0.6f * room / std::max(1.0f, paint.Width(goal, 0.6f))));
            continue;
        }
        std::string name;
        for (uint32_t n = 0; n < kNameBytes; ++n) { const char c = char(Mem::Read8(g_players[i].work + 0x3CA + n)); if (!c) break; name += c; }
        const Rgb c = PlayerColor(i);
        const uint32_t rgb = uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b;
        const float half = 320 * FfccWide::Factor(), x = i & 1 ? 320.f : 320 - half, y = i & 2 ? 224.f : 0.f;
        for (const auto& [ex, ey, ew, eh] : {std::array{x, y, half, 2.f}, std::array{x, y + 222, half, 2.f}, std::array{x, y, 2.f, 224.f}, std::array{x + half - 2, y, 2.f, 224.f}})
            paint.Image(-1, ex, ey, ew, eh, 0, 0, 1, 1, 1, rgb);
        const std::string label = "P" + std::to_string(i + 1) + "  " + name, goal = Goal(i);
        const float said = status(x + half - 2, y + 207, 15, 0.6f, still ? "Paused" : "Not paused", true);
        const float w = paint.Width(label, 0.6f) + 16;
        const float at = goal.empty() ? x + half / 2 - w / 2 : x + 2;
        paint.Image(-1, at, y + 207, w, 15, 0, 0, 1, 1, 0.85f, rgb);
        paint.Line(at + w / 2, y + 214.5f, label, kCream, 0.6f, 0.5f);
        if (!goal.empty()) paint.Line(at + w + 6, y + 214.5f, goal, kGold, std::min(0.55f, 0.55f * (half - 16 - w - said) / std::max(1.0f, paint.Width(goal, 0.55f))));
    }
    *ctx = *registers;
}

void Memory(FfccSmooth::Regions& used) {
    for (uint32_t i = 0; i < 4; ++i) if (g_players[i].state == State::Open || g_players[i].state == State::Leaving) {
        used.push_back(FfccSmooth::StageUsed(WorkStage(i)));
        used.emplace_back(kPoses + i * 2 * kPosesSize, 2 * kPosesSize);
    }
}
void PictureLists(std::vector<uint32_t>& lists) {
    size_t n = 0;
    for (const Range& r : kOwn) { if (kMenuPcs + 0x84C >= r.at && kMenuPcs + 0x84C < r.at + r.size) { n += (kMenuPcs + 0x84C - r.at) / 4; break; } n += r.size / 4; }
    for (const Player& p : g_players) if (p.state == State::Open) { lists.push_back(p.own[n]); lists.push_back(p.own[n + 1]); }      // 0x84C and 0x850
}
uint32_t Value(uint32_t player, uint32_t at) {
    if (player > 3 || g_players[player].state != State::Open) return 0;
    size_t n = 0;
    for (const Range& r : kOwn) { if (at >= r.at && at < r.at + r.size) return g_players[player].own[n + (at - r.at) / 4]; n += r.size / 4; }
    return 0;
}
std::shared_ptr<void> Keep() {
    if (!AnyOpen()) return nullptr;
    const auto kept = std::make_shared<std::array<Player, 4>>();
    std::copy(std::begin(g_players), std::end(g_players), kept->begin());
    return kept;
}
void PutBack(const std::shared_ptr<void>& kept) {
    if (kept) { const auto& from = *std::static_pointer_cast<std::array<Player, 4>>(kept); std::copy(from.begin(), from.end(), std::begin(g_players)); }
}

void CloseAll(CpuContext* ctx) {
    for (uint32_t i = 0; i < 4; ++i) Leave(ctx, i);
    Pause(ctx, false);
}

} // namespace FfccMenus

// ---- what the game asks its handhelds, answered by the menus
namespace {
bool OnePlayer() { return Mem::Read8(kOnePlayer) != 0; }
}
constexpr uint32_t kGbaPlugged = 0x00040000u, kPadPlugged = 0x09000000u, kNothingPlugged = 0x40u;
extern "C" {
// CPad::Frame asks this to tell a handheld from a controller: there are only controllers now.
uint32_t SIProbe_ffcc(uint32_t port) { return FfccPadConnected(port) ? kPadPlugged : 0; }
// The rest of the game wants a handheld for everybody as soon as several play.
uint32_t menus_GetPadType(uint32_t, uint32_t port) {
    if (port > 3 || (port && OnePlayer()) || !FfccPadConnected(port)) return kNothingPlugged;
    if (FfccSoloOnTitle()) return kPadPlugged;                  // "use a controller to play single-player mode"
    return OnePlayer() ? kPadPlugged : kGbaPlugged;
}
uint32_t menus_Connected(uint32_t, uint32_t port) { return FfccPadConnected(port) ? 1 : 0; }
uint32_t menus_GetCtrlMode(uint32_t, uint32_t port) { return FfccMenus::Open(port) ? 1 : 0; }
uint32_t menus_SetCtrlMode(uint32_t, uint32_t port, uint32_t mode) {
    if (g_current >= 0 || OnePlayer()) return 0;
    if (mode) Want(port); else Unwant(port);
    return 0;
}
uint32_t menus_ChgCtrlMode(uint32_t, uint32_t port) {
    if (g_current >= 0 || OnePlayer() || port > 3) return 0;
    // Only a level's opening asks for this: it hands everybody the handheld to get ready. Now each opens a menu if they
    // like, so the game does not stop in the middle of the scene.
    if (FfccMenus::Open(port)) Unwant(port);
    return 0;
}
uint32_t menus_SetOpenMenu(uint32_t, uint32_t port, uint32_t menu) {
    if (port > 3 || !(menu & 0xFF)) return 0;
    if (OnePlayer()) Want(port, int(menu & 0xFF) - 1); else g_players[port].tab = int(menu & 0xFF) - 1;
    return 0;
}
uint32_t menus_GetMType(uint32_t, uint32_t port) { return port < 4 ? g_players[port].linkMode : 0; }
uint32_t menus_SetMType(uint32_t, uint32_t port, uint32_t mode) { if (port < 4) g_players[port].linkMode = uint8_t(mode); return 0; }
void menus_Shop(uint32_t, uint32_t port) { Want(port); }
uint32_t menus_Letters(uint32_t, uint32_t port) { return kLetters + (g_current >= 0 ? uint32_t(g_current) : port & 3) * kLettersSize; }
uint32_t menus_Yes(uint32_t, uint32_t) { return 1; }
uint32_t menus_None(uint32_t, uint32_t) { return 0; }
void menus_Nothing(uint32_t) {}

// Everybody in a shop shares one set of its pictures: the first to leave would take them away from the others.
int g_shopUsers = 0;
uint32_t g_shopSlot = 0;
void menus_loadshop_80052128(CpuContext* ctx) {
    if (g_current < 0) { func_80052128(ctx); return; }
    if (g_shopUsers > 0) {
        // The shop fetches its first piece again, and the cache (CAmemCacheSet) has no answer for a piece that is out already.
        const uint32_t head = Mem::Read32(0x80275EE8u + 0x22E18 + g_shopSlot * 0x38), pieces = Mem::Read32(0x80275E8Cu + 0x58);
        Mem::Write32(pieces + Mem::Read16(Mem::Read32(head + 0x10)) * 28, 0);
        ++g_shopUsers;
        ctx->gpr[3] = g_shopSlot;
        return;
    }
    const uint32_t stage = Mem::Read32(kMenuPcs + 0xF4);
    Mem::Write32(kMenuPcs + 0xF4, MakeStage(kShopMemory, kShopSize));
    func_80052128(ctx);
    Mem::Write32(kMenuPcs + 0xF4, stage);
    g_shopSlot = ctx->gpr[3];
    if (int32_t(g_shopSlot) >= 0) g_shopUsers = 1;
}
void menus_leaveshop_80052100(CpuContext* ctx) {
    if (g_current >= 0 && g_shopUsers > 0 && ctx->gpr[4] == g_shopSlot && --g_shopUsers > 0) return;
    func_80052100(ctx);
}

// The game's own runs of the single menu: ours replace them.
void menus_calc_80149E5C(CpuContext*) {}
void menus_draw_80149534(CpuContext*) {}
void menus_mode_80096800(CpuContext* ctx) { FfccMenus::CloseAll(ctx); func_80096800(ctx); }
}
PPC_NATIVE_OVERRIDE(8018588c, SIProbe_ffcc, uint32_t, (uint32_t a0), (a0));
PPC_NATIVE_OVERRIDE(800a6ac4, menus_GetPadType, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));
PPC_NATIVE_OVERRIDE(800a7660, menus_Connected, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));      // GetGBAConnect
PPC_NATIVE_OVERRIDE(800a76f8, menus_GetCtrlMode, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));
PPC_NATIVE_OVERRIDE(800a7750, menus_SetCtrlMode, uint32_t, (uint32_t a0, uint32_t a1, uint32_t a2), (a0, a1, a2));
PPC_NATIVE_OVERRIDE(800a78ac, menus_ChgCtrlMode, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));
PPC_NATIVE_OVERRIDE(800a6094, menus_SetOpenMenu, uint32_t, (uint32_t a0, uint32_t a1, uint32_t a2), (a0, a1, a2));
PPC_NATIVE_OVERRIDE(800a6b2c, menus_GetMType, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));
PPC_NATIVE_OVERRIDE(800a6b90, menus_SetMType, uint32_t, (uint32_t a0, uint32_t a1, uint32_t a2), (a0, a1, a2));
PPC_NATIVE_OVERRIDE_VOID(800cb8c0, menus_Shop, (uint32_t a0, uint32_t a1), (a0, a1));                // SetShopFlg
PPC_NATIVE_OVERRIDE_VOID(800cb818, menus_Shop, (uint32_t a0, uint32_t a1), (a0, a1));                // SetSmithFlg
PPC_NATIVE_OVERRIDE(800a72b4, menus_Letters, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));        // GetLetterBuffer
PPC_NATIVE_OVERRIDE(800a754c, menus_Yes, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));            // GetGBAStart
PPC_NATIVE_OVERRIDE(800a6aa0, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // IsThreadRunning
PPC_NATIVE_OVERRIDE_VOID(800b22f4, menus_Nothing, (uint32_t a0), (a0));                              // CreateInit
PPC_NATIVE_OVERRIDE(800a7568, menus_Yes, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));            // IsInitSend
PPC_NATIVE_OVERRIDE(800a74b8, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // GBAReady
PPC_NATIVE_OVERRIDE(800ae020, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // GetPadData
PPC_NATIVE_OVERRIDE(800b1ec8, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // LoadBin
PPC_NATIVE_OVERRIDE(800a72c4, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // SendAllStat
PPC_NATIVE_OVERRIDE(800a6e38, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // DelItem
PPC_NATIVE_OVERRIDE(800a6f3c, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // SetItem
PPC_NATIVE_OVERRIDE(800a6620, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // SetCmdLst
PPC_NATIVE_OVERRIDE(800a6524, menus_None, uint32_t, (uint32_t a0, uint32_t a1), (a0, a1));           // SetTmpArti
PPC_NATIVE_OVERRIDE_VOID(800ae2cc, menus_Nothing, (uint32_t a0), (a0));                              // ThreadInit
PPC_NATIVE_OVERRIDE_VOID(800b2134, menus_Nothing, (uint32_t a0), (a0));                              // Destroy
PPC_NATIVE_OVERRIDE_VOID(800a6ab8, menus_Nothing, (uint32_t a0), (a0));                              // ExitThread
PPC_NATIVE_OVERRIDE_VOID(800a6724, menus_Nothing, (uint32_t a0), (a0));                              // RestartThread
PPC_NATIVE_OVERRIDE_VOID(801a7460, menus_Nothing, (uint32_t a0), (a0));                              // GBAInit
REGISTER_NATIVE_FUNCTION_AS(0x80052128, menus_loadshop_80052128, "menus_loadshop_80052128");      // CPartPcs::LoadMenuPdt
REGISTER_NATIVE_FUNCTION_AS(0x80052100, menus_leaveshop_80052100, "menus_leaveshop_80052100");    // CPartPcs::ReleasePdt
REGISTER_NATIVE_FUNCTION_AS(0x80149E5C, menus_calc_80149E5C, "menus_calc_80149E5C");
REGISTER_NATIVE_FUNCTION_AS(0x80149534, menus_draw_80149534, "menus_draw_80149534");
REGISTER_NATIVE_FUNCTION_AS(0x80096800, menus_mode_80096800, "menus_mode_80096800");

extern "C" void func_8014C6BC(CpuContext* ctx);   // CMenuPcs::ChkUnite(slot, int found[5][2]): what could be joined there
extern "C" void menus_joins_8014c6bc(CpuContext* ctx) {
    if (g_current < 0 || g_mayJoin[g_current]) { func_8014C6BC(ctx); return; }
    if (const uint32_t found = ctx->gpr[5]) for (uint32_t i = 0; i < 10; ++i) Mem::Write32(found + i * 4, 0xFFFFFFFFu);
    ctx->gpr[3] = 0;
}
REGISTER_NATIVE_FUNCTION_AS(0x8014C6BC, menus_joins_8014c6bc, "menus_joins_8014c6bc");

// The game reads joined spells in the command list only while one player plays; several could not have any. Now a player who
// is alone here can, so these four look in every mode.
extern "C" void func_8009F2A4(CpuContext* ctx);   // CCaravanWork::GetNextCmdListIdx
extern "C" void func_8009F458(CpuContext* ctx);   // GetCmdListItem
extern "C" void func_8009F730(CpuContext* ctx);   // GetMagicCharge
extern "C" void func_8009F890(CpuContext* ctx);   // IsSelectedCmdList
namespace {
void WithJoined(CpuContext* ctx, void (*original)(CpuContext*)) {
    const uint8_t one = Mem::Read8(kOnePlayer);
    if (!one) Mem::Write8(kOnePlayer, 1);
    original(ctx);
    if (!one) Mem::Write8(kOnePlayer, 0);
}
}
extern "C" void joined_next_8009f2a4(CpuContext* ctx) { WithJoined(ctx, func_8009F2A4); }
extern "C" void joined_item_8009f458(CpuContext* ctx) { WithJoined(ctx, func_8009F458); }
extern "C" void joined_charge_8009f730(CpuContext* ctx) { WithJoined(ctx, func_8009F730); }
extern "C" void joined_selected_8009f890(CpuContext* ctx) { WithJoined(ctx, func_8009F890); }
REGISTER_NATIVE_FUNCTION_AS(0x8009F2A4, joined_next_8009f2a4, "joined_next_8009f2a4");
REGISTER_NATIVE_FUNCTION_AS(0x8009F458, joined_item_8009f458, "joined_item_8009f458");
REGISTER_NATIVE_FUNCTION_AS(0x8009F730, joined_charge_8009f730, "joined_charge_8009f730");
REGISTER_NATIVE_FUNCTION_AS(0x8009F890, joined_selected_8009f890, "joined_selected_8009f890");

// ---- what the game says about handhelds
extern "C" void func_8009B168(CpuContext* ctx);   // CMes::Set
extern "C" void func_80098C90(CpuContext* ctx);   // CMes::Draw
extern "C" void func_80179328(CpuContext* ctx);   // CMenuPcs::CalcOptionMenu
extern "C" void func_8017698C(CpuContext* ctx);   // CMenuPcs::DrawOptionMenu
extern "C" void words_set_8009B168(CpuContext* ctx) {
    static const std::pair<std::string, std::string> other[] = {         // as long as the original: the text carries codes and is measured
        {"SELECT", "START "}, {"accessing your Game Boy Advance", "accessing your personal mailbox"}, {"to your Game Boy Advance", "to your main menu screen"},
    };
    if (const uint32_t text = ctx->gpr[4]; Ram(text)) {
        std::string words;
        for (uint32_t i = 0; i < 1500; ++i) if (const char c = char(Mem::Read8(text + i))) words += c; else break;
        for (const auto& [from, to] : other)
            for (size_t at = 0; (at = words.find(from, at)) != std::string::npos; at += from.size())
                for (size_t i = 0; i < to.size(); ++i) Mem::Write8(text + uint32_t(at + i), uint8_t(to[i]));
    }
    func_8009B168(ctx);
}
extern "C" void words_draw_80098C90(CpuContext* ctx) {                   // pictures of a controller's buttons, not a handheld's
    const uint8_t one = Mem::Read8(kOnePlayer);
    Mem::Write8(kOnePlayer, 1);
    func_80098C90(ctx);
    Mem::Write8(kOnePlayer, one);
}
extern "C" void options_calc_80179328(CpuContext* ctx) {                 // the fifth option was the handhelds' colours
    constexpr uint32_t row = kMenuPcs + 0x8E;
    const uint8_t before = Mem::Read8(row);
    func_80179328(ctx);
    if (Mem::Read8(row) == 4) Mem::Write8(row, before == 0 ? 3 : 0);
}
extern "C" void options_draw_8017698C(CpuContext* ctx) {
#if FFCC_JAPAN
    Mem::Write8(0x801DAA30u, 0);                                          // its name, which the menu copies from here
#else
    static const uint32_t nothing = Scratch() + 0x5800;
    Mem::Write8(nothing, 0);
    const uint32_t name = 0x80215A48u + (Mem::Read8(kGame + 8 + 6) - 1u) * 80 + 6 * 4;
    Mem::Write32(name, nothing);
#endif
    func_8017698C(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8009B168, words_set_8009B168, "words_set_8009B168");
REGISTER_NATIVE_FUNCTION_AS(0x80098C90, words_draw_80098C90, "words_draw_80098C90");
REGISTER_NATIVE_FUNCTION_AS(0x80179328, options_calc_80179328, "options_calc_80179328");
REGISTER_NATIVE_FUNCTION_AS(0x8017698C, options_draw_8017698C, "options_draw_8017698C");

#endif // RECOMP_PROJECT_FFCC
