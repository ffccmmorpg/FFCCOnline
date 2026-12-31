#include "online_map.h"
#include "online_monsters.h"
#include "online_level.h"

#include "../ffcc_rate.h"
#include "online_draw.h"
#include "online_ghosts.h"
#include "online_json.h"
#include "online_menu.h"
#include "online_people.h"
#include "online_prizes.h"
#include "online_scale.h"
#include "online_share.h"
#include "online_sound.h"
#include "online_stand.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <utility>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8001BF9C(CpuContext* ctx);   // CMath::Rand

namespace FfccOnline {
namespace MapCode {

using Mem = ::Memory;

// PAL addresses: FFCC-Decomp, config/GCCP01/symbols.txt; CGame::CGameWork in include/ffcc/game.h.
constexpr uint32_t kWork = 0x8021EEC0u + 8, kShown = 0x80299F60u + 0x12A0, kAt = 0x15C, kTurn = 0x1A8;
// What a caravan shares: the year, the stages' states, the chalice's element, story flags and numbers.
struct Part { uint32_t at, size; };
constexpr Part kStory[] = {{0x08, 4}, {0x28, 0x78}, {0x10B4, 4}, {0x10B8, 0x314}};
// Script variables that say where a scene begins, and what a meeting on the road is about.
constexpr int kCarry[] = {59, 60, 61, 62, 95, 96, 97, 98, 356, 357, 358, 361};
constexpr int kNode = 61, kBefore = 62, kShip = 2014;
constexpr uint32_t kEventWords = 0x9A4;
constexpr uint32_t kNextAsked = 0x8021EEC0u + 0xCB28, kNextScene = 0x8021EEC0u + 0xCB30;      // CGame::m_newGameFlag, m_nextScript
constexpr int kSettle = 50, kOwnWay = 125;

struct Hop { int64_t serial = 0; int from = 0, pad = 0; };
struct Driver { bool known = false, idle = false; int node = 0, before = 0; bool ship = false; };

int g_now = 0, g_entered = 0, g_lost = 0, g_toldAt = -1000, g_fadeAt = 0, g_goAt = 0, g_hostSince = 0;
int64_t g_serial = 0, g_heard = 0, g_storyAge = 0;    // g_storyAge: how far the story is; who comes late with an older one is told
std::string g_area, g_previous, g_me, g_host, g_hostNow, g_crown, g_crownName, g_next, g_hostName;
std::string g_journey;                                // the journey we are taken along on; empty: we set out ourselves
std::deque<std::string> g_made;                       // journeys that lie behind us
bool g_again = false;                                 // the scene we are in is loaded once more
bool g_world = false, g_company = false, g_hadCompany = false, g_met = false, g_ride = false, g_wasIdle = false;
int g_idleNode = 0, g_still = 0, g_pressing = 0, g_roundAt = -1000;
uint32_t g_rounds = 0;
int g_heldAt = 0;                                       // since then our own script waits to leave the map
std::string g_held;                                     // for this scene
bool g_asked = false;                                   // the hooks have asked for the next scene
float g_x = 0, g_z = 0;
std::optional<Cart> g_cart;                           // ours, for the others
uint32_t g_cartObject = 0;
bool g_open = false;                                  // the map without a menu over it
std::deque<Hop> g_hops;
Driver g_driver;
std::vector<int64_t> g_carried;
Json g_sound;                                         // the music for the scene we are taken to
size_t g_storySaid = 0, g_seenBy = 0;
bool g_headStory = false;                             // our story is the one of the caravan's host, or came from them

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void Note(const std::string& what) { static const bool on = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr; if (on) RT_LOG(RT_TAG_OS) << "map: " << what << std::endl; }
bool Riding() { return g_world && g_company && !g_host.empty() && g_host != g_me; }

std::string Story() {
    static const char* const digits = "0123456789abcdef";
    std::string out;
    for (const Part& p : kStory) for (uint32_t i = 0; i < p.size; ++i) { const uint8_t b = Mem::Read8(kWork + p.at + i); out += digits[b >> 4]; out += digits[b & 15]; }
    return out;
}
void HearStory(const std::string& text) {
    size_t size = 0, n = 0;
    for (const Part& p : kStory) size += p.size * 2;
    if (text.size() != size || text.find_first_not_of("0123456789abcdef") != std::string::npos) return;
    int changed = 0;
    const auto digit = [](char c) { return uint8_t(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (const Part& p : kStory) for (uint32_t i = 0; i < p.size; ++i, n += 2) {
        const uint8_t b = uint8_t(digit(text[n]) << 4 | digit(text[n + 1]));
        if (Mem::Read8(kWork + p.at + i) != b) { Mem::Write8(kWork + p.at + i, b); ++changed; }
    }
    if (changed) Note("the host's story, " + std::to_string(changed) + " bytes changed");
}
// Whoever is first in a town leads there, also a guest whose caravan's host is on the way: only the latter's story counts.
bool Heads() { const View v = Look(); return std::any_of(v.members.begin(), v.members.end(), [](const Member& m) { return m.head && Mine(m); }); }
// The host tells whoever arrives how the story stands, and on the map whenever it changes.
void TellStory(const Scene& around) {
    if (!g_company || g_host != g_me || g_now % 10 != 0) return;
    size_t who = 0;
    for (const Traveller& t : around.others) if (t.caravan == around.caravan) who = who * 31 + std::hash<std::string>()(t.id);
    who += size_t(around.friends);
    size_t story = 0;
    std::string text;
    if (g_world || who != g_seenBy) { text = Story(); story = std::hash<std::string>()(text); }
    if (g_world && g_storySaid && story != g_storySaid) ++g_storyAge;
    if (who == g_seenBy && (!g_world || story == g_storySaid)) return;
    g_seenBy = who; g_storySaid = story;
    Json m = Json().Set("a", g_area).Set("W", text).Set("Wn", g_storyAge);
    if (Heads()) m.Set("Wh", true);
    if (!g_world) m.Set("B", SoundState());
    Tell(m);
}

bool OwnScene(const std::string& name) {                // scenes that belong to one player, or to none
    return name.empty() || name == "world" || name == "title" || name == "startmap" || name.rfind("farewell", 0) == 0 || name.rfind("ff", 0) == 0;
}
void Go(const std::string& name, const std::vector<int64_t>& carried, int in, const Json& sound = Json()) {
    if (g_goAt) return;
    g_next = name; g_carried = carried; g_sound = sound; g_goAt = g_now + in;
}

void Settle(const Scene& around) {                      // the crown does not jump while everybody is still loading
    if (around.host != g_hostNow) { g_hostNow = around.host; g_hostSince = g_now; }
    if (g_goAt) return;                                 // nor for those who are only about to follow
    int here = LocalPlayers();
    for (const Traveller& t : around.others) if (t.caravan == around.caravan) here += std::max<int>(1, int(t.actors.size()));
    if (g_now - g_hostSince < kSettle || ((!g_company || here < CaravanPlayers()) && g_now - g_entered < 400)) return;     // friends may still be loading
    g_crown = g_company ? around.host : std::string();
    if (around.hostName.empty() || around.hostName == g_crownName || (!g_company && !g_hadCompany)) return;
    g_crownName = around.hostName;
    ShowNotice(around.host == g_me ? "You are the host now." : g_crownName + " is the host now.", 5);
    RT_LOG(RT_TAG_OS) << "online: the host is " << g_crownName << (around.host == g_me ? " (this PC)" : "") << std::endl;
}

void ToHost() {                                         // opens the map again where they are
    std::vector<int64_t> carried;
    for (const int i : kCarry) carried.push_back(i == 59 ? 9 : i == 60 ? 1 : i == kNode ? g_driver.node : i == kBefore ? g_driver.before : int64_t(Mem::Read32(ScriptGlobal(i))));
    Go("world", carried, 30);
}

// Only the host meets somebody on the road, or leads into a place. The scripts of those who ride along look for the story's
// meetings as well, and may find another one: they ask for its scene, and wait here for where the host goes.
void Hold() {
    if (!g_world || g_asked) return;
    if (Riding() && Mem::Read32(kNextAsked)) {
        std::string next;
        for (uint32_t i = 0; i < 15; ++i) { const char c = char(Mem::Read8(kNextScene + i)); if (!c) break; next += c; }
        if (OwnScene(next)) return;
        Mem::Write32(kNextAsked, 0);
        g_held = next; g_heldAt = g_now;
        Note("our own way to " + next + " waits for the host");
    }
    if (!g_heldAt || g_goAt) return;
    if (!Riding()) {                                    // nobody to wait for any more
        g_heldAt = 0;
        PutString(kNextScene, g_held, 16);
        Mem::Write32(kNextAsked, 1);
    } else if (g_now - g_heldAt > 8 * kGameRate && g_driver.known) { g_heldAt = 0; Note("the host goes nowhere"); ToHost(); }
}

void World(const Scene& around) {
    const bool ship = Mem::Read32(ScriptGlobal(kShip)) != 0;
    const uint32_t cart = ScriptObject("Basha", ship ? 1 : 0);
    g_ride = false;
    g_cartObject = cart;
    if (!cart) return;
    const bool map = Mem::Read32(ScriptVar(cart, 38)) != 0;
    const float x = GetF(cart + kAt), z = GetF(cart + kAt + 8);
    const bool moves = std::hypot(x - g_x, z - g_z) > 0.05f;
    g_x = x; g_z = z;
    g_still = moves ? 0 : g_still + 1;
    // The cart's script counts the rounds of its main loop, and stops counting while it takes the cart somewhere.
    const uint32_t rounds = Mem::Read32(ScriptVar(cart, 6));
    if (std::exchange(g_rounds, rounds) != rounds) g_roundAt = g_now;
    const bool idle = map && !moves && g_still > 3 && Mem::Read32(ScriptVar(cart, 36)) == 0 && g_now - g_roundAt < 3;
    g_open = map && Mem::Read32(ScriptVar(cart, 36)) == 0;
    const int node = int(Mem::Read32(ScriptGlobal(kNode))), before = int(Mem::Read32(ScriptGlobal(kBefore)));

    if (map) g_cart = Cart{x, GetF(cart + kAt + 4), z, std::remainder(GetF(cart + kTurn), 6.2831853f), ship, idle ? node : g_cart && !moves && g_cart->stop == node ? node : -1};

    if (!Riding()) {
        g_hops.clear(); g_driver = Driver(); g_lost = 0;
        Json hops = Json::List();

        const int pad = int(Mem::Read32(ScriptVar(cart, 29)) & 15);
        if (!idle && g_wasIdle && map && !ship && pad && !(Mem::Read32(ScriptVar(cart, 30)) & 0x300)) {
            Json hop = Json::List();
            hop.Add(++g_serial); hop.Add(g_idleNode); hop.Add(pad);
            hops.Add(std::move(hop));
            Note("drives on from " + std::to_string(g_idleNode) + " with " + std::to_string(pad));
        }
        const bool news = idle != g_wasIdle || !hops.Items().empty() || g_now - g_toldAt > 40;
        if (idle && !g_wasIdle) Note("stands at " + std::to_string(node) + ", came from " + std::to_string(before));
        if (idle) g_idleNode = node;
        g_wasIdle = idle;
        if (!news || !g_company) return;
        g_toldAt = g_now;
        Json state = Json::List();
        for (const int64_t v : {int64_t(idle), int64_t(idle ? node : g_idleNode), int64_t(before), int64_t(ship)}) state.Add(v);
        Tell(Json().Set("a", g_area).Set("M", std::move(state)).Set("H", std::move(hops)));
        return;
    }

    g_ride = map;
    if (idle && !g_wasIdle) Note("rides to " + std::to_string(node));
    g_wasIdle = idle; g_idleNode = node;
    if (!idle) { if (g_pressing) { if (!g_hops.empty()) g_hops.pop_front(); g_pressing = 0; } g_lost = 0; return; }
    if (g_driver.ship || g_goAt) return;                // a voyage ends in a scene; that brings everybody there
    if (!g_hops.empty() && g_hops.front().from == node && g_hops.size() < 4) {
        if (++g_pressing < 75) return;
        g_hops.clear();
    } else if (!g_hops.empty()) g_hops.clear();
    g_pressing = 0;
    // Somewhere else than the host: open the map again where they are.
    if (!g_driver.known || !g_driver.idle || g_driver.node == node) { g_lost = 0; return; }
    if (++g_lost < 40) return;
    g_lost = 0;
    Note("catches up from " + std::to_string(node) + " to " + std::to_string(g_driver.node));
    ToHost();
}

} // namespace MapCode

void MapHear(CpuContext* ctx, const Told& told) {
    using namespace MapCode;
    const Json& m = *told.what;
    const bool host = told.host;
    if (const std::string story = m["W"].Text(); !story.empty()) {
        const int64_t age = m["Wn"].Int(g_storyAge);
        const bool head = m["Wh"].True(), as = head || (host && !g_headStory && !Heads());                 // of two that are as far, whose counts
        if ((g_world || g_now - g_entered < 150) && (age > g_storyAge || (as && age == g_storyAge))) { HearStory(story); g_storyAge = age; g_headStory = head; }
        else if (host && age < g_storyAge) { Tell(Json().Set("a", g_area).Set("W", Story()).Set("Wn", g_storyAge)); Note("the host's story is old"); }
    }
    if (host && !g_world && !m["B"].IsNull() && m["G"].IsNull() && g_now - g_entered < 150) SoundJoin(ctx, m["B"]);
    if (host && g_world) {
        if (const std::vector<Json>& v = m["M"].Items(); v.size() >= 4) g_driver = {true, v[0].Int() != 0, int(v[1].Int()), int(v[2].Int()), v[3].Int() != 0};
        for (const Json& row : m["H"].Items()) {
            const std::vector<Json>& v = row.Items();
            if (v.size() >= 3 && (v[2].Int() & 15) && g_hops.size() < 16) g_hops.push_back({v[0].Int(), int(v[1].Int()), int(v[2].Int() & 15)});
        }
    }
    if (const std::vector<Json>& v = m["G"].Items(); v.size() == 1 + std::size(kCarry)) {
        const std::string name = v[0].Text();
        if (name.empty() || name.size() > 15 || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) return;
        if ((g_world && !host) || (name != "world" && OwnScene(name)) || (g_world && name == "world")) return;
        std::vector<int64_t> carried;
        for (size_t i = 1; i < v.size(); ++i) carried.push_back(v[i].Int());
        // Who follows says so once more, for those who came in between. Whoever has made that journey already is not meant.
        const std::string journey = m["Gi"].Text();
        if (!journey.empty() && std::find(g_made.begin(), g_made.end(), journey) != g_made.end()) return;
        Note(told.from + " goes to " + name);
        if (!g_goAt) g_journey = journey;
        Go(name, carried, g_world ? 45 : kOwnWay, m["B"]);      // elsewhere our own scripts mostly do the same by themselves
    }
}

void MapFrame(CpuContext* ctx, const Scene& around, const std::string& area, bool world) {
    using namespace MapCode;
    ++g_now;
    if (area != g_area || std::exchange(g_again, false)) {
        if (!g_area.empty() && area != g_area) { g_previous = g_met ? g_area : std::string(); g_met = false; }
        if (area == g_area) Note("the same scene again");
        g_again = false;
        g_area = area; g_world = world; g_entered = g_now;
        g_hops.clear(); g_driver = Driver(); g_lost = g_goAt = g_pressing = g_fadeAt = 0; g_still = 0;
        g_asked = false; g_heldAt = 0;
        g_wasIdle = g_ride = g_company = false; g_seenBy = g_storySaid = 0; g_toldAt = -1000;
        g_host.clear(); g_hostName.clear(); g_journey.clear();
        g_cart.reset(); g_cartObject = 0; g_open = false;
    }
    Hold();
    if (around.area != area) {
        if (Riding() && around.me.empty()) {            // the connection is gone, and with it whoever leads: our player steers again
            Note("nobody leads the way any more");
            g_company = g_ride = false; g_host.clear(); g_hostName.clear(); g_hops.clear(); g_driver = Driver();
            g_lost = g_pressing = 0;
        }
        return;
    }
    g_me = around.me; g_host = around.host; g_hostName = around.hostName;
    const bool company = around.friends > 1;
    if (company != g_company) { g_company = company; g_toldAt = -1000; g_seenBy = 0; }
    if (company) g_hadCompany = g_met = true;
    Settle(around);
    if (world) {
        const auto registers = *ctx;
        for (const Told& t : TakeTold()) if ((*t.what)["a"].Text() == g_area) MapHear(ctx, t);
        World(around);
        *ctx = registers;
        GhostsFrame(ctx, g_cartObject, g_open);
    }
    TellStory(around);
    // The training ends where it was entered from: on the map the first time, at the port later. Who came by "Join" does not know that.
    if (company && g_now - g_entered == 2 * kGameRate && area.rfind("tutorial_0", 0) == 0 && Mem::Read32(ScriptGlobal(kCarry[0])) == 9)
        Mem::Write32(ScriptGlobal(kCarry[0]), Mem::Read16(kWork + 0x11CC + 23 * 2) ? 1 : 0);
    static bool prizes = false;
    if (std::exchange(prizes, PrizesOpen()) && !PrizesOpen()) ++g_storyAge;          // the level is done: who left it early does not know
    if (g_goAt && !g_world && !(Mem::Read32(kShown) & 1)) { g_goAt = std::max(g_goAt, g_now + 46); g_fadeAt = 0; }      // never out of a scene that is still running here, nor dark before it is over
    if (g_goAt && !g_world && PrizesOpen()) { g_goAt = std::max(g_goAt, g_now + kOwnWay); g_fadeAt = 0; }                       // nor before our players have their prizes
    if (g_goAt && !g_fadeAt && g_now >= g_goAt - 45) { g_fadeAt = g_now; SoundFade(ctx, g_sound); if (g_next != "world") ShowNotice("The caravan moves on...", 4); }
}

bool TakeTravel(std::string& scene) {
    using namespace MapCode;
    if (!g_goAt || g_now < g_goAt || !g_fadeAt) return false;
    for (size_t i = 0; i < std::size(kCarry) && i < g_carried.size(); ++i) Mem::Write32(ScriptGlobal(kCarry[i]), uint32_t(g_carried[i]));
    scene = g_next;
    SoundTake(g_sound);
    g_goAt = 0;
    if (!g_world && scene.substr(0, scene.find('_')) != g_area.substr(0, g_area.find_first_of("_/"))) ForgetLevel();
    RT_LOG(RT_TAG_OS) << "online: going to " << scene << " with the caravan" << std::endl;
    return true;
}

void MapAsked() { MapCode::g_asked = true; }

std::string MapLeaving(std::string next) {
    using namespace MapCode;
    // Two are through with something at nearly the same time, and their scripts lead to different places: the first one decides.
    if (g_company && !g_world && g_goAt && g_next != next && !OwnScene(next)) {
        for (size_t i = 0; i < std::size(kCarry) && i < g_carried.size(); ++i) Mem::Write32(ScriptGlobal(kCarry[i]), uint32_t(g_carried[i]));
        SoundTake(g_sound);
        Note("with the friends to " + g_next + ", not to " + next);
        next = g_next;
    }
    g_goAt = 0;
    g_again = !g_area.empty() && g_area.substr(0, g_area.find('/')) == next;
    if (!g_company || (g_world && g_host != g_me) || (next != "world" && OwnScene(next)) || (g_world && next == "world")) return next;
    Json v = Json::List();
    v.Add(next);
    for (const int i : kCarry) v.Add(int64_t(Mem::Read32(ScriptGlobal(i))));
    static int journeys = 0;
    if (g_journey.empty()) g_journey = g_me + "." + std::to_string(++journeys);
    g_made.push_back(g_journey);
    if (g_made.size() > 16) g_made.pop_front();
    Json m = Json().Set("a", g_area).Set("G", std::move(v)).Set("Gi", std::exchange(g_journey, std::string())).Set("B", SoundState());
    if (g_world) m.Set("W", Story()).Set("Wn", ++g_storyAge);
    Tell(m);
    Note("leads to " + next);
    return next;
}

void MapTest(int node) {
    using namespace MapCode;
    for (uint32_t i = 0; i < 4; ++i) if (const uint32_t p = Mem::Read32(0x8021EEC0u + 0xC5B0 + i * 4); p >= 0x80000000u && p < 0x81800000u) {
        const uint32_t word = Mem::Read32(p + 0x58) + kEventWords + 5 * 2;      // the farewell has been seen
        Mem::Write16(word, uint16_t(Mem::Read16(word) | 1));
    }
    Mem::Write16(kWork + 0x11CC + 23 * 2, 1);           // and the first meeting on the road
    std::vector<int64_t> carried;
    for (const int i : kCarry) carried.push_back(i == 59 ? 9 : i == 60 ? 1 : i == kNode || i == kBefore ? node : int64_t(Mem::Read32(ScriptGlobal(i))));
    g_goAt = 0;
    Go("world", carried, 10);
}
void MapAway(const std::string& scene) {
    using namespace MapCode;
    if (scene.rfind("farewell", 0) != 0) {              // that is told on the way: the caravan may be gone when it is over
        if (!g_area.empty()) g_previous = g_met ? g_area : std::string();
        if (OwnScene(scene) && scene != "world") g_previous.clear();
    }
    if (scene == "title" || scene == "startmap") { g_storyAge = 0; g_headStory = false; }
    g_met = false;
    g_area.clear(); g_crown.clear(); g_world = g_company = g_ride = false; g_goAt = g_fadeAt = 0;
}

// On the map after a scene with the others, but the caravan's host is somewhere else. Whoever is late goes after them.
bool HostElsewhere() {
    using namespace MapCode;
    if (!g_world || g_previous.empty() || g_goAt || g_now - g_entered > 1000 || g_hostName.empty()) return false;
    const Caravan caravan = Look().caravan;
    return !caravan.where.empty() && !caravan.head.empty() && caravan.head != g_hostName;
}
bool Strayed() {
    using namespace MapCode;
    if (!g_world || g_previous.empty() || g_goAt || g_now - g_entered < 75 || g_now - g_entered > 1000) return false;
    const std::string where = Look().caravan.where;
    const bool there = where.empty() || g_previous.rfind(where + "/", 0) == 0;       // where we come from: they may only be slower
    return HostElsewhere() ? !there || g_now - g_entered > 250 : !g_company && !there;
}

bool MapPads(uint16_t& buttons) {
    using namespace MapCode;
    const bool unsettled = g_world && ((g_company && g_now - g_hostSince < kSettle) || HostElsewhere());       // the host may still be loading, on the way here, or gone on
    if (!g_ride && !unsettled) return false;
    buttons = uint16_t(buttons & 0x200);                // the caravan's menu stays our own
    if (g_ride && !g_hops.empty() && g_pressing > 0) buttons = uint16_t(g_hops.front().pad);
    return true;
}

bool MapStray() {
    using namespace MapCode;
    if (!Strayed()) return false;
    g_previous.clear(); g_made.clear();
    return true;
}

bool MapGoing() { return MapCode::g_goAt && !MapCode::g_world; }
float MapFade() { using namespace MapCode; return g_fadeAt ? std::clamp(float(g_now - g_fadeAt) / 40.0f, 0.0f, 1.0f) : 0.0f; }
bool IsHost(const std::string& id) { return !id.empty() && MapCode::g_crown == id; }

std::optional<Cart> MapCart() { return MapCode::g_cart; }

void MapDraw(CpuContext* ctx) {
    using namespace MapCode;
    if (g_world) GhostsDraw(ctx);
    if (g_crown.empty() || g_area.empty()) return;
    if (g_world) {
        if (!g_ride && g_host != g_me) return;
        Painter p(ctx);
        p.Text(-200, -200, " ", kCream, 0.7f);
        const std::string text = g_host == g_me ? "You lead the way" : g_crownName + " leads the way";
        p.Shade(20, 18, p.Width(text, 0.7f) + 48, 26, 0.6f);
        p.Crown(30, 25, 18, 1);
        p.Line(56, 31, text, kCream, 0.7f);
    } else if (g_crown == g_me && (Mem::Read32(kShown) & 1)) {
        Painter p(ctx);
        p.Crown(30, 8, 22, 1);
    } else if (const int corner = CornerOf(g_crown); corner > 0 && (Mem::Read32(kShown) & 1)) {
        Painter p(ctx);
        p.Crown(corner & 1 ? 610 : 30, corner & 2 ? 360 : 8, 22, 1);
    }
}

} // namespace FfccOnline

using namespace FfccOnline;

// Meetings on the road are drawn by lot, on the host's PC only.
extern "C" void online_rand_8001bf9c(CpuContext* ctx) {
    const bool lot = ctx->gpr[4] == 100 && MapCode::Riding();
    const int fixed = LevelDice(int(ctx->gpr[4]));
    func_8001BF9C(ctx);
    if (lot) ctx->gpr[3] = 0;
    if (fixed >= 0) ctx->gpr[3] = uint32_t(fixed);
}
REGISTER_NATIVE_FUNCTION_AS(0x8001BF9C, online_rand_8001bf9c, "online_rand_8001bf9c");

#endif // RECOMP_PROJECT_FFCC
