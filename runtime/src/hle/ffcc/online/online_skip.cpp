// See online_skip.h. The levels' scripts (class Location_Title) count their intro in their own variables and leave it when
// a controller's Start goes down. Here Start is a vote; with the last one the script gets to see the button.
#include "online_skip.h"

#include "../ffcc_controls.h"
#include "../ffcc_rate.h"
#include "memory.h"
#include "online_draw.h"
#include "online_menu.h"
#include "online_people.h"
#include "online_scale.h"
#include "runtime_log.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccOnline {
namespace SkipCode {
using Mem = ::Memory;
constexpr uint32_t kGameAt = 0x8021EEC0u, kPartyList = kGameAt + 0x20, kScriptAt = 0x80299F60u;
constexpr uint32_t kPadsAt = 0x80244140u + 4, kPadStep = 0x54;
constexpr uint16_t kStartKey = 0x1000;
constexpr int kRunning = 2018, kLeft = 1067;             // the script's variables: 1 during the intro; below 0 once it is over

const std::string kOpening = "ff44_1";

struct Votes { int yes = 0, players = 1, seen = 0; };
std::map<std::string, Votes> g_others;                   // by PC
int g_now = 0, g_since = 0, g_toldAt = 0;
unsigned g_mine = 0;                                     // a bit for every player of this PC
int g_yes = 0, g_all = 0;                                // with everybody's

uint32_t Variable(int index) {
    uint32_t values = 0, value = 0;
    if (!Mem::TryRead32(kScriptAt + 0xC, values) || values < 0x80000000u || !Mem::TryRead32(values + uint32_t(ScriptNumber(index)) * 4, value)) return 0;
    return value;
}
bool Intro(const std::string& scene, bool online) {                   // the same variables mean other things in other scripts
    static const char* const levels[] = {"cave_0", "city_0", "desert_0", "fort_0", "gigas_0", "gob_0", "kinoko_0", "lava_0", "meteo_0", "mine_0", "river_0", "ruin_0", "swamp_0", "water_0"};
    if (scene == kOpening) return online;
    return std::find(std::begin(levels), std::end(levels), scene) != std::end(levels) && Variable(kRunning) == 1 && int32_t(Variable(kLeft)) >= 0;
}
unsigned Players(bool opening) {                         // their characters do not stand in the level yet
    if (opening) { unsigned out = 0; for (uint32_t i = 0; i < 4; ++i) out |= unsigned(CurrentJourney().party[i] >= 0) << i; return out ? out : 1; }
    if (Mem::Read8(kGameAt + 8)) return 1;               // the second place is the moogle's
    unsigned out = 0;
    for (uint32_t i = 0; i < 4; ++i) out |= unsigned(int32_t(Mem::Read32(kPartyList + i * 4)) >= 0) << i;
    return out;
}
int Count(unsigned bits) { int n = 0; for (; bits; bits &= bits - 1) ++n; return n; }
void SkipHear(const Told& told) {
    const std::vector<Json>& v = (*told.what)["k"].Items();
    if (v.size() < 2 || (g_others.size() > 64 && !g_others.count(told.from))) return;
    Votes& o = g_others[told.from];
    o.players = int(std::clamp<int64_t>(v[1].Int(), 1, 4));
    o.yes = int(std::clamp<int64_t>(v[0].Int(), 0, o.players));
    o.seen = g_now;
}
} // namespace SkipCode

// Nobody stands anywhere yet, so the friends meet in a place of its own.
std::string SkipArea(const std::string& scene) { return SkipCode::Intro(scene, true) ? scene + "/intro" : std::string(); }

void SkipPads(bool online) {
    using namespace SkipCode;
    ++g_now;
    const std::string scene = SceneName();
    if (!Intro(scene, online)) { g_others.clear(); g_since = g_mine = 0; g_yes = g_all = 0; return; }
    if (!g_since) g_since = g_now;
    const unsigned players = Players(scene == kOpening);
    const std::string area = SkipArea(scene);
    if (online) for (const Told& t : TakeTold()) if ((*t.what)["a"].Text() == area) SkipHear(t);
    int yes = 0, all = std::max(1, Count(players));
    const int here = all;
    for (auto it = g_others.begin(); it != g_others.end();) {      // only friends in this intro can be heard
        if (!online || g_now - it->second.seen > 3 * kGameRate) { it = g_others.erase(it); continue; }
        yes += it->second.yes; all += it->second.players; ++it;
    }
    if (online && g_now - g_since < 15 * kGameRate) all = std::max(all, scene == kOpening ? CaravanPlayers() : LevelPlayers());      // a friend may still be loading
    const unsigned before = g_mine;
    if (all > 1) for (uint32_t i = 0; i < 5; ++i) {      // the fifth is all of them together
        const uint32_t pad = kPadsAt + i * kPadStep;
        const uint16_t down = Mem::Read16(pad + 4);
        if (!(down & kStartKey)) continue;
        if (i < 4 && (here == 1 || players >> i & 1)) g_mine |= here == 1 ? 1u : 1u << i;
        Mem::Write16(pad + 4, uint16_t(down & ~kStartKey));
    } else if (Mem::Read16(kPadsAt + 4) & kStartKey) g_mine = 1;
    const int mine = std::min(Count(g_mine), here);
    if (online && (g_mine != before || g_now - g_toldAt >= 10)) {
        Json row = Json::List();
        row.Add(int64_t(mine)); row.Add(int64_t(here));
        Tell(Json().Set("a", area).Set("k", std::move(row)));
        g_toldAt = g_now;
    }
    if (g_yes != yes + mine) RT_LOG(RT_TAG_OS) << "online: skip the intro " << yes + mine << "/" << all << std::endl;
    g_yes = yes + mine; g_all = all;
}

bool SkipPress() {
    using namespace SkipCode;
    if (!g_mine || g_yes < g_all) return false;
    for (const uint32_t pad : {kPadsAt, kPadsAt + 4 * kPadStep}) Mem::Write16(pad + 4, uint16_t(Mem::Read16(pad + 4) | kStartKey));
    return true;
}

void SkipDraw(CpuContext* ctx) {
    using namespace SkipCode;
    if (g_all < 2 || (g_yes == 0 && g_now - g_since > 8 * kGameRate)) return;
    const std::string line = FfccControls::Hint(SceneName() == kOpening ? "START: Skip the opening" : "START: Skip the intro") + "   " + std::to_string(g_yes) + "/" + std::to_string(g_all);
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);
    const float w = p.Width(line, 0.7f) + 32;
    p.Shade(320 - w / 2, 406, w, 28, 0.7f);
    p.Line(320, 420, line, g_mine ? kGold : kCream, 0.7f, 0.5f);
}

} // namespace FfccOnline

#endif // RECOMP_PROJECT_FFCC
