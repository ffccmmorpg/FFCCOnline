#include "online_scale.h"
#include "online_menu.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_80068DF8(CpuContext* ctx);   // CFlatRuntime::Create(file): a level's scripts
extern "C" void func_8009E678(CpuContext* ctx);   // CMonWork::Init(kind, values, 0): a monster's health

bool FfccOnlineTravelling();
bool FfccOnlineOut();

namespace FfccOnline {
namespace ScaleCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, include/ffcc (game, cflat_runtime, gobjwork).
constexpr uint32_t kGameWork = 0x8021EEC0u + 8, kPartyList = kGameWork + 0x18, kMonsterList = 0x8021EEC0u + 0xC5D0;
constexpr uint32_t kFileSize = 4;                  // after the first letters, CFLT
constexpr uint32_t kWork = 0x58, kMaxHp = 0x1A, kHp = 0x1C;
constexpr int kMost = 4;
constexpr int kLater = 40, kFewer = 250;            // frames until somebody more, or fewer, counts

std::map<uint32_t, std::array<uint16_t, kMost>> g_health;      // by the monster's values: its health for one to four players
int g_level = 0;                    // the level was filled for so many
int g_now = 1;                      // so many are fighting
int g_other = 0, g_otherFor = 0;
std::string g_scaledIn;

bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
std::string Text(uint32_t at, uint32_t most) { std::string s; for (uint32_t i = 0; i < most; ++i) { const char c = char(Mem::Read8(at + i)); if (!c) break; s += c; } return s; }

uint32_t Find(uint32_t from, uint32_t end, const char* what, uint32_t size) {
    for (uint32_t p = from; p + size <= end; ++p) {
        uint32_t i = 0;
        while (i < size && Mem::Read8(p + i) == uint8_t(what[i])) ++i;
        if (i == size) return p;
    }
    return 0;
}
void Number(uint32_t code, int n) { Mem::Write8(code, 3); Mem::Write32(code + 1, uint32_t(n)); }        // "push this number"
// The script that places the monsters asks how many play. It gets the number put in the place of the question, in the
// file: the game starts the script while it still takes the file in.
bool Answer(uint32_t file, uint32_t end, int players) {
    const uint32_t name = Find(file, end, "SPAWN_MONSTER", 14);
    // "push global 463, look at it again": followed by a comparison for every number of players.
    const uint32_t code = name ? Find(name, std::min(end, name + 2000), "\x00\x00\x01\xCF\x09\x3A", 6) : 0;
    if (!code) return false;
    // Before that it asks for the one-player mode, which means one without asking further: not among friends.
    const uint32_t alone = code - 33;                                   // "push system value -118, go on below if it is 0"
    if (Mem::Read8(alone) == 0 && Mem::Read32(alone + 1) == 0xFFFF8A09u && Mem::Read8(alone + 5) == 8) {
        Number(alone, 0);
    }
    Number(code, players);
    return true;
}
// Everybody would arrive on the first player's spot. The script has places for up to four next to each other and asks how
// many play and which of them this is: it gets the caravan's numbers. The PC with the most players comes first; only a second
// PC with several has to walk them apart (Spread in online_people.cpp).
void Places(uint32_t file, uint32_t end, int players) {
    int before = 0, mine = LocalPlayers();
    bool passed = false;
    for (const Member& m : Look().members) {
        if (Mine(m)) passed = true;
        else if (m.out && (m.players > mine || (m.players == mine && !passed))) before += m.players;
    }
    if (players < 2 || before >= players || (before && mine > 1)) return;
    const uint32_t code = Find(file, end, "Map_First_Pos_Set", 17);
    if (!code) return;
    const uint32_t most = std::min(end, code + 2000);
    if (const uint32_t at = Find(code, most, "\x00\x00\x01\xCF\x09\x3A", 6)) Number(at, players);
    if (mine == 1) for (uint32_t at = code; (at = Find(at, most, "\x00\x00\x01\xD1\x09\x3A", 6)); ) Number(at, before);
    RT_LOG(RT_TAG_OS) << "online: start place " << before + 1 << " of " << players << std::endl;
}

} // namespace ScaleCode

int LocalPlayers() {
    using namespace ScaleCode;
    if (FfccOnlineOut() && !FfccOnlineTravelling()) return std::clamp(CurrentJourney().Players(), 1, kMost);      // the opening: the game knows nobody yet
    if (Mem::Read8(kGameWork)) return 1;            // one player; the moogle has a place in the list
    int n = 0;
    for (uint32_t i = 0; i < 4; ++i) n += int32_t(Mem::Read32(kPartyList + i * 4)) >= 0;
    return std::clamp(n, 1, kMost);
}
int CaravanPlayers() {              // everybody who is out with the caravan
    using namespace ScaleCode;
    const View v = Look();
    if (!v.joined) return 0;
    int n = 0;
    for (const Member& m : v.members) if (m.out) n += std::max(1, m.players);
    return std::clamp(std::max(n, LocalPlayers()), 1, kMost);
}
int LevelPlayers() { return ScaleCode::g_level; }

// Somebody joins or leaves in the middle of a level: what lives keeps the share of its health that it had.
void ScaleFrame(const Scene& around, const std::string& area, int players) {
    using namespace ScaleCode;
    if (!g_level) return;
    int here = players;
    if (around.area == area) for (const Traveller& t : around.others) if (t.caravan == around.caravan) here += std::max<int>(1, int(t.actors.size()));
    here = std::clamp(here, 1, kMost);
    if (g_scaledIn != area) { g_scaledIn = area; g_other = 0; g_otherFor = 0; }
    if (here == g_now) g_otherFor = 0;
    else if (here != g_other) { g_other = here; g_otherFor = 1; }
    else if (++g_otherFor > (here > g_now ? kLater : kFewer)) {
        RT_LOG(RT_TAG_OS) << "online: enemies for " << here << " instead of " << g_now << std::endl;
        g_now = here; g_otherFor = 0;
    }
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t o = Mem::Read32(kMonsterList + i * 4), work = Valid(o) ? Mem::Read32(o + kWork) : 0;
        if (!Valid(work)) continue;
        const auto it = g_health.find(work);
        const int most = Mem::Read16(work + kMaxHp), hp = Mem::Read16(work + kHp);
        if (it == g_health.end() || !hp || !most) continue;
        const int wanted = it->second[size_t(g_now - 1)];
        if (most == wanted || std::find(it->second.begin(), it->second.end(), most) == it->second.end()) continue;     // else its script has given it other health
        Mem::Write16(work + kMaxHp, uint16_t(wanted));
        Mem::Write16(work + kHp, uint16_t(std::clamp((hp * wanted + most / 2) / most, 1, wanted)));
    }
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_scripts_80068df8(CpuContext* ctx) {
    using namespace ScaleCode;
    const uint32_t file = ctx->gpr[4];
    g_level = 0;
    const int out = CaravanPlayers();
    if (!out || !Valid(file)) { func_80068DF8(ctx); return; }
    const uint32_t end = file + std::min(Mem::Read32(file + kFileSize), 0x400000u);
    const uint32_t at = Find(file, std::min(end, file + 0x100), "NAME", 4);
    std::string name = at ? Text(at + 16, 0x80) : std::string();        // C:\...\river_0.cft
    name = name.substr(name.find_last_of("\\/") + 1);
    name = name.substr(0, name.find('.'));
    // Friends are there already: the same monsters as they have.
    const View v = Look();
    const auto there = v.levels.find(name);
    g_level = there != v.levels.end() ? there->second : out;
    g_now = out;
    g_health.clear();
    const bool placed = Answer(file, end, g_level);
    Places(file, end, out);
    RT_LOG(RT_TAG_OS) << "online: " << name << " filled for " << g_level << ", " << out << " travel" << (placed ? "" : ", no monsters to place") << std::endl;
    func_80068DF8(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80068DF8, online_scripts_80068df8, "online_scripts_80068df8");

extern "C" void online_health_8009e678(CpuContext* ctx) {
    using namespace ScaleCode;
    if (!g_level) { func_8009E678(ctx); return; }
    const uint32_t work = ctx->gpr[3];
    const auto start = std::make_unique<CpuContext>(*ctx);
    const uint8_t alone = Mem::Read8(kGameWork);
    std::array<uint32_t, 4> party;
    for (uint32_t i = 0; i < 4; ++i) party[i] = Mem::Read32(kPartyList + i * 4);
    std::array<uint16_t, kMost> health{};
    Mem::Write8(kGameWork, 0);
    for (int n = 1; n <= kMost; ++n) {
        for (int i = 0; i < 4; ++i) Mem::Write32(kPartyList + uint32_t(i) * 4, i < n ? 0u : 0xFFFFFFFFu);
        *ctx = *start;
        func_8009E678(ctx);
        health[size_t(n - 1)] = Mem::Read16(work + kMaxHp);
    }
    Mem::Write8(kGameWork, alone);
    for (uint32_t i = 0; i < 4; ++i) Mem::Write32(kPartyList + i * 4, party[i]);
    g_health[work] = health;
    Mem::Write16(work + kMaxHp, health[size_t(g_now - 1)]);
    Mem::Write16(work + kHp, health[size_t(g_now - 1)]);
}
REGISTER_NATIVE_FUNCTION_AS(0x8009E678, online_health_8009e678, "online_health_8009e678");

#endif // RECOMP_PROJECT_FFCC
