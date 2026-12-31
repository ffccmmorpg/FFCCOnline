#include "online_level.h"
#include "online_monsters.h"

#include "online_draw.h"
#include "online_json.h"
#include "online_people.h"
#include "online_share.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <tuple>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8010B1A8(CpuContext* ctx);   // CGBaseObj::onPush(other, type)

namespace FfccOnline {
namespace LevelCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kChalice = kGameAt + 0xC7D0, kEventWork = kGameAt + 8 + 0x11CC;
constexpr uint32_t kFlat = 0x80299F60u, kFirst = kFlat + 0x8CC, kNext = 0x24, kVars = 0x10, kClass = 0x14, kFlags = 0x38;
constexpr uint32_t kId = 0x30, kWorkOf = 0x58, kAt = 0x15C, kTurnAt = 0x1A8, kTurnGoal = 0x1B4, kKind = 0x500, kCarries = 0x6F0, kLife = 0x1C;
constexpr int kStage = 51, kPlayers = 463;      // the scripts' variables: the level's state, how many play on this PC
constexpr uint32_t kRiddle = kEventWork + 40 * 2;                // how far desert_0's riddle is solved
constexpr int kChaliceMark = 4;
constexpr int kDiary = 99, kDiaryRows = 256;                     // what the last dungeon's questions are about
constexpr uint32_t kMap = 0x80245764u;                              // g_MapMng
constexpr uint32_t kShown = kFlat + 0x12A0;                      // bit 0 clear: a scene plays

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
int Get(uint32_t object, int n) { return int32_t(Mem::Read32(ScriptVar(object, n))); }
void Put(uint32_t object, int n, int v) { Mem::Write32(ScriptVar(object, n), uint32_t(v)); }
int Stage(int i) { return int32_t(Mem::Read32(ScriptGlobal(kStage + i))); }
void SetStage(int i, int v) { Mem::Write32(ScriptGlobal(kStage + i), uint32_t(v)); }
uint32_t Player(int i) { const uint32_t o = Mem::Read32(kParty + uint32_t(i) * 4); return Valid(o) && Valid(Mem::Read32(o + kWorkOf)) ? o : 0; }
bool Stands(uint32_t player) { return Mem::Read16(Mem::Read32(player + kWorkOf) + kLife) != 0; }
bool Moogle(int i) { return i == 1 && Mem::Read8(kGameAt + 8) != 0; }        // he fills the second place for a single player

enum class Way {
    None,
    Push,       // its own script is told that somebody stands on it
    Weight,     // counts the people on it: one more in the given variable
    Ride,       // leaves when everybody is on it, wherever they play
    Switch,     // fires once its variable 5 is set
    Cart, Crate, Goblin, Riddle,
    Tribe,      // a plate for one tribe only: whichever the sign shows
    Mio,        // the last dungeon's scenes: started by talking to her
};
struct Rule { const char* scene; const char* name; Way way; int var; };
constexpr Rule kRules[] = {
    {"", "SwitchSphere", Way::Switch, 20},
    {"", "myFootSwitchAnim", Way::Push, 0}, {"", "myFunsuiSw", Way::Push, 0}, {"river_1", "BossQuad", Way::Push, 0},
    {"", "SinkQuad", Way::Weight, 15}, {"", "myStairFlip", Way::Weight, 18},
    {"cave_0", "elevater", Way::Ride, 18}, {"kinoko_0", "myKinokoJump", Way::Ride, 14},
    {"mine_0", "Truck", Way::Cart, 0}, {"mine_0", "Woodbox", Way::Crate, 0}, {"lava_1", "EventGob_a", Way::Goblin, 0}, {"desert_0", "EventCamera", Way::Riddle, 0},
    {"", "raceSw", Way::Tribe, 14}, {"last_", "EventDirector", Way::Mio, 5},
};
// Lasting state. A friend's variable has all bits of `when` and ours has not: ours gets `set`, and the level's script does the rest.
struct Latch { const char* scene; int index, when, set; };
constexpr Latch kLatches[] = {
    {"cave_0", 0, 64, 7}, {"cave_0", 0, 128, 56}, {"cave_1", 4, 8, 7},
    {"city_0", 3, 1, 1}, {"city_0", 4, 20, 20}, {"city_0", 4, 64, 64},
    {"city_1", 5, 24, 24}, {"city_1", 6, 24, 24}, {"city_1", 6, 1, 1}, {"city_1", 6, 2, 2}, {"city_1", 6, 4, 4}, {"city_1", 6, 32, 32},
    {"city_1", 5, 1, 1}, {"city_1", 5, 2, 2}, {"city_1", 5, 4, 4}, {"city_1", 5, 32, 32 | 0x1FFE0000},
    {"lava_0", 0, 1, 1}, {"lava_0", 0, 2, 2}, {"lava_1", 0, 4, 4}, {"lava_1", 0, 8, 8}, {"lava_1", 0, 16, 16},
    {"fort_0", 7, 1, 1},
    // The giants' house: who is beaten there.
    {"gigas_", 0, 1, 1}, {"gigas_", 0, 2, 2}, {"gigas_", 0, 4, 4}, {"gigas_", 0, 8, 8}, {"gigas_", 0, 16, 16}, {"gigas_", 0, 32, 32},
    {"gigas_", 0, 64, 64}, {"gigas_", 0, 128, 128}, {"gigas_", 0, 256, 256}, {"gigas_", 0, 512, 512},
};
// The same for switches: every bit belongs to one of them, which is then set off here as well.
struct Bits { const char* scene; int index, bit, count, first; };
// The European desert counts its switches from another bit than the others; friends hear of them the European way.
#if FFCC_USA || FFCC_JAPAN
constexpr int kDesertBit = 0;
#else
constexpr int kDesertBit = 2;
#endif
int64_t StageForFriends(const std::string& scene, int i, int v) { return i == 5 && scene.rfind("desert_", 0) == 0 ? int64_t(int32_t(uint32_t(v) << (2 - kDesertBit))) : v; }
int StageFromFriends(const std::string& scene, int i, int v) { return i == 5 && scene.rfind("desert_", 0) == 0 ? int(uint32_t(v) >> (2 - kDesertBit)) : v; }
constexpr Bits kSwitchBits[] = {
    {"city_0", 0, 8, 2, 30000},                                  // one switch, two bits
    {"water_0", 4, 0, 6, 29000}, {"gob_0", 4, 0, 9, 24000}, {"gob_1", 5, 0, 13, 24100},
    {"desert_1", 5, kDesertBit, 12, 14100}, {"meteo_0", 6, 0, 11, 31000}, {"ruin_0", 5, 0, 1, 2500},
    {"ruin_1", 5, 1, 1, 2510}, {"meteo_1", 5, 0, 10, 31100},
};
// Plates that remember who was on them, one by one: two friends may each do their part.
constexpr Bits kSingleBits[] = {{"city_1", 5, 3, 2, 0}, {"city_1", 5, 17, 12, 0}};
// Talking to Mio starts one of these.
constexpr int kMioScenes[] = {203, 207, 215, 216, 235, 240, 246, 250, 261, 277};
// Which tribe the sign in the giants' house stands for.
constexpr int kSignTribe[4] = {0, 3, 1, 2};

using Key = std::pair<int, int>;                                 // which rule, and the thing's number
struct Friend { std::map<Key, std::set<int>> on; int heard = -1000, alive = 1, since = 0; bool told = false, stood = false; int stage[8] = {}, extra = 0; };
struct Ride { bool going = false, known = false; int goUntil = -1000, apart = 0, ready = 0, since = 0; };     // known: a lift is on the host's floor, not on the one a fresh level begins with

int g_now = 0;
std::string g_scene;
std::map<int, int> g_classes;                                    // the script's class -> which rule
std::map<Key, std::map<int, int>> g_on;                          // what our own players stand on, and when they last did
std::map<Key, std::set<int>> g_said;
std::map<std::string, Friend> g_friends;
std::map<uint32_t, int> g_fired;                                 // the last seen variable 5
std::map<Key, Ride> g_rides;
std::map<int, int> g_struck, g_deaf;                             // desert_0's three stones: struck as last seen, and until when a friend's blow keeps them deaf
std::vector<int> g_was;                                          // desert_0's variables as last seen
int g_saidAt = -1000, g_stageAt = -1000, g_alive = 0, g_sign = -1, g_signSaid = -1, g_dice = 0, g_mio = 0, g_mioUntil = 0;
std::string g_diceScene;
bool g_wasStory = true;
size_t g_company = 0;
bool g_shared = false, g_passing = false;

bool Alive(uint32_t o) { return int16_t(Mem::Read16(o + kClass)) >= 0 && (Mem::Read8(o + kFlags) & 0xC0) == 0 && Valid(Mem::Read32(o + kVars)); }
int RuleOf(uint32_t o) { const auto it = g_classes.find(int16_t(Mem::Read16(o + kClass))); return it == g_classes.end() ? -1 : it->second; }
int NumberOf(int rule, uint32_t o) { return kRules[rule].way == Way::Riddle || kRules[rule].way == Way::Cart ? 0 : Get(o, kRules[rule].way == Way::Switch ? 20 : 0); }
template <class F> void Things(F f) {
    uint32_t o = Mem::Read32(kFirst + kNext);
    for (int i = 0; i < 600 && Valid(o) && o != kFirst; ++i) {
        const uint32_t next = Mem::Read32(o + kNext);
        if (Alive(o)) if (const int r = RuleOf(o); r >= 0) f(o, r, Key(r, NumberOf(r, o)));
        o = next;
    }
}
// "last_" is every room of that dungeon.
bool In(const std::string& scene, const char* where) { const std::string w(where); return w.empty() || scene == w || (w.back() == '_' && scene.rfind(w, 0) == 0); }
bool SameStage(const std::string& scene, const char* where) { return scene.substr(0, scene.find('_')) == std::string(where).substr(0, std::string(where).find('_')); }
bool InStory() { return (Mem::Read32(kShown) & 1) == 0; }
uint32_t Work(int n) { return kEventWork + uint32_t(n) * 2; }
void Note(const std::string& what) { RT_LOG(RT_TAG_OS) << "online: level " << g_scene << ": " << what << std::endl; }
std::string Text(const Key& k) { return std::string(kRules[k.first].name) + " " + std::to_string(k.second); }

uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}
Json List(std::initializer_list<int64_t> values) { Json j = Json::List(); for (const int64_t v : values) j.Add(v); return j; }

// The scripts are told who did it. A friend is no object here, so our first player stands in, placed where it matters.
struct StandIn {
    uint32_t p = Player(0);
    float was[5] = {};
    StandIn(float x, float y, float z, float turn) {
        if (!p) return;
        for (uint32_t i = 0; i < 3; ++i) was[i] = GetF(p + kAt + i * 4);
        was[3] = GetF(p + kTurnAt); was[4] = GetF(p + kTurnGoal);                 // the scripts ask for the second
        PutF(p + kAt, x); PutF(p + kAt + 4, y); PutF(p + kAt + 8, z); PutF(p + kTurnAt, turn); PutF(p + kTurnGoal, turn);
    }
    ~StandIn() { if (p) { for (uint32_t i = 0; i < 3; ++i) PutF(p + kAt + i * 4, was[i]); PutF(p + kTurnAt, was[3]); PutF(p + kTurnGoal, was[4]); } }
};

// The sign goes round by itself: variable 15 is the next face, 14 the time this one has been up.
uint32_t Sign() { return g_scene.rfind("gigas_", 0) == 0 ? ScriptObject("myMapGimmik", 0) : 0; }
int Face(uint32_t sign) { return (Get(sign, 15) + 3) & 3; }
int PlatesDown() { int down = 0; Things([&](uint32_t o, int r, const Key& key) { if (kRules[r].way == Way::Tribe && Get(o, 14) == 2 && key.second >= 0 && key.second < 31) down |= 1 << key.second; }); return down; }

// The last dungeon's questions come from one diary, the host's: which ones, the answers, and the pages they are about.
Json Questions() {
    Json q = Json::List();
    q.Add(int64_t(Mem::Read16(Work(100))));
    for (int i = 149; i < 176; ++i) q.Add(int64_t(Mem::Read16(Work(i))));
    for (int i = 171; i < 176; ++i) q.Add(int64_t(Mem::Read32(ScriptGlobal(kDiary + std::min<int>(Mem::Read16(Work(i)), kDiaryRows - 1)))));
    return q;
}
void Ask(const std::vector<Json>& q) {
    if (q.size() < 33) return;
    Mem::Write16(Work(100), uint16_t(q[0].Int()));
    for (int i = 149; i < 176; ++i) Mem::Write16(Work(i), uint16_t(q[size_t(i - 148)].Int()));
    for (int i = 171; i < 176; ++i) if (const int row = int(Mem::Read16(Work(i))); row < kDiaryRows) Mem::Write32(ScriptGlobal(kDiary + row), uint32_t(q[size_t(i - 171 + 28)].Int()));
}

// Without five questions in the diary last_5 sends its player on to last_6, away from his friends. The host's questions follow anyway.
void FillDiary() {
    if (Look().caravan.party < 2) return;
    int count = int32_t(Mem::Read32(ScriptGlobal(kDiary + kDiaryRows)));
    bool filled = false;
    for (int kind = 21; kind < 27; ++kind) {                         // the sixth is there because the last row is never asked
        bool known = false;
        for (int i = 0; i + 1 < count; ++i) known |= int(Mem::Read32(ScriptGlobal(kDiary + i)) & 511) == kind;
        if (known || count >= kDiaryRows) continue;
        Mem::Write32(ScriptGlobal(kDiary + count++), uint32_t(kind) | 1u << 9);
        filled = true;
    }
    if (!filled) return;
    Mem::Write32(ScriptGlobal(kDiary + kDiaryRows), uint32_t(count));
    Note("too few pages in the diary for the questions, now " + std::to_string(count));
}

void Fire(CpuContext* ctx, uint32_t o, const Key& key, const std::vector<Json>& v) {
    const Way way = kRules[key.first].way;
    if (way == Way::Mio) {
        g_mio = int(v[2].Int()); g_mioUntil = g_now + 250;
        if (std::find(std::begin(kMioScenes), std::end(kMioScenes), g_mio) == std::end(kMioScenes)) g_mio = 0;
        return;
    }
    if (way == Way::Goblin ? Get(o, 5) == 1001 : way != Way::Riddle && Get(o, 5) != 0) return;
    const int value = int(v[2].Int());
    Note("a friend sets off " + Text(key) + " (" + std::to_string(value) + ")");
    if (way == Way::Switch) Put(o, 5, value);
    else if (way == Way::Goblin) {
        if (const uint32_t p = Player(0)) ScriptCall(ctx, o, "onDamageEventGob_a", {Mem::Read16(p + kId), 0, 0, 0, 0, 0});
    } else if (way == Way::Cart && v.size() >= 7) {
        const float x = float(v[3].Int()) / 100, z = float(v[4].Int()) / 100, turn = float(v[5].Int()) / 1000;
        PutF(o + kAt, x); PutF(o + kAt + 8, z); PutF(o + kTurnAt, turn); PutF(o + kTurnAt + 12, turn);
        PutF(ScriptVar(o, 14), float(v[6].Int()) / 100);
        StandIn hitter(x - 10 * std::sin(turn), GetF(o + kAt + 4), z - 10 * std::cos(turn), turn);       // it rolls away from the blow
        if (hitter.p) ScriptCall(ctx, o, "onDamageTruck", {Mem::Read16(hitter.p + kId), 0, 0, 0, 0, 0});
    } else if (way == Way::Riddle && v.size() >= 6) {
        Mem::Write16(kRiddle, uint16_t(std::max<int64_t>(int16_t(Mem::Read16(kRiddle)), std::clamp<int64_t>(v[3].Int(), 0, 9))));
        SetStage(4, int(v[4].Int())); SetStage(2, int(v[5].Int()));
        g_was = {Stage(2), Stage(4)};
        ScriptCall(ctx, o, "setPRGEventCamera", {uint32_t(value)});
    }
    g_fired[o] = Get(o, 5);
}

// A lift that has been standing on another floor than the host's is set there, without a ride: that would take our players along.
void LevelLifts(CpuContext* ctx, const Friend& host) {
    Things([&](uint32_t o, int r, const Key& key) {
        if (kRules[r].way != Way::Ride || kRules[r].var != 18 || key.second < 1 || key.second > 7) return;
        Ride& ride = g_rides[key];
        const bool same = (Stage(key.second) != 0) == (host.stage[key.second] != 0);
        if (ride.going || (ride.known && g_now < ride.goUntil) || same) { ride.apart = 0; ride.known |= same; return; }
        if (ride.apart == 0) ride.apart = g_now;
        if (ride.known && g_now - ride.apart < 125) return;      // no longer the ride itself; who has just come is set there at once
        ride.known = true;
        Note("catches up, " + Text(key));
        ride.apart = 0;
        SetStage(key.second, host.stage[key.second]);
        const uint32_t n = uint32_t(key.second), at = host.stage[n] != 0 ? 180 : 0, part = 11 + (n - 1) * 7;      // as initelevater does
        for (uint32_t i = 0; i < 5; ++i) Call(ctx, 0x8002F710, {kMap, part + i, at, at, 0});                         // CMapMng::SetMapAnimID
        Call(ctx, 0x8002F6D4, {kMap, Call(ctx, 0x8002F9EC, {kMap, part + 5}), at, at, 0});                           // SetMapObjMime, GetMapObjIdx
        Call(ctx, 0x8002FD9C, {kMap, 12 + n, at ? 44u : 47u});                                                       // SetIdGrpMask
        Call(ctx, 0x8002FD9C, {kMap, 23 + n, at ? 47u : 44u});
    });
}

void SetCart(uint32_t cart, const Friend& f) {
    Note("catches up, the cart");
    for (int i = 4; i < 8; ++i) SetStage(i, f.stage[i]);
    const float turn = float(f.stage[7]) / 100000;
    PutF(cart + kAt, float(f.stage[5]) / 1000); PutF(cart + kAt + 8, float(f.stage[6]) / 1000);
    PutF(cart + kTurnAt, turn); PutF(cart + kTurnAt + 12, turn);
    PutF(ScriptVar(cart, 14), float(f.stage[4]) / 1000);
}
// Should the mine's cart have come to another place than the host's: once both stand still, the host's place counts.
void LevelCart(const Friend& host) {
    static std::array<int, 6> before{};
    static int since = 0;
    uint32_t cart = 0;
    Things([&](uint32_t o, int r, const Key&) { if (kRules[r].way == Way::Cart) cart = o; });
    const std::array<int, 6> now{Stage(4), Stage(5), Stage(6), host.stage[4], host.stage[5], host.stage[6]};
    const bool apart = cart && Get(cart, 5) == 0 && (now[4] || now[5]) && std::hypot(float(now[1] - now[4]), float(now[2] - now[5])) > 5000;
    if (!apart || now != before) { before = now; since = g_now; return; }
    if (g_now - since < 5 * kGameRate) return;
    since = g_now;
    SetCart(cart, host);
}

// The city's seals want a spell first and then a blow; the walls open only with the seals' own scripts. False: none of them is left.
bool CitySeals(int bits) {
    bool any = false;
    Things([&](uint32_t o, int r, const Key& key) {
        const int i = key.second - 30100;
        if (kRules[r].way != Way::Switch || i < 0 || i > 5 || !(bits & 1 << i) || (Stage(6) & 1 << i)) return;
        any = true;
        if (Get(o, 5) != 0) return;
        const int next = Get(o, 2) & 1 ? Get(o, 23) & 112 : key.second;
        if (next == 0) return;
        Note("catches up, seal " + std::to_string(key.second) + " (" + std::to_string(next) + ")");
        Put(o, 5, next); g_fired[o] = next;
    });
    return any;
}
// The seals beside the city's boss close again after a while, so only a lasting difference to the host's counts.
void BossSeals(const Friend& host) {
    static std::array<int, 2> since{};
    static int last = 0;
    if (g_now - std::exchange(last, g_now) > 50) since = {g_now, g_now};                  // another visit
    Things([&](uint32_t o, int r, const Key& key) {
        const int i = key.second - 30200;
        if (kRules[r].way != Way::Switch || i < 0 || i > 1) return;
        const int bit = 64 << i;
        const bool there = (host.stage[6] & bit) != 0, here = (Stage(6) & bit) != 0;
        if (there == here || (there && Get(o, 5) != 0)) { since[size_t(i)] = g_now; return; }
        if (g_now - since[size_t(i)] < 6 * kGameRate) return;
        since[size_t(i)] = g_now;
        Note("catches up, seal " + std::to_string(key.second) + (there ? " broken" : " whole"));
        if (there) { Put(o, 5, 2048); g_fired[o] = 2048; } else SetStage(6, Stage(6) & ~bit);
    });
}

// The doors that open for a burning, frozen or stunned creature on a plate: the script moves them only for whoever sees the creature
// there before the state arrives, everybody else stood before a shut door for good.
void CityDoors(CpuContext* ctx, int bits) {
    constexpr struct { int bit; uint32_t part; } kDoors[] = {{1, 12}, {2, 14}, {4, 13}};
    for (const auto& d : kDoors) if (bits & d.bit) {
        Note("catches up, door " + std::to_string(d.part));
        const uint32_t object = Call(ctx, 0x8002F9EC, {kMap, d.part});                 // GetMapObjIdx
        if (int32_t(object) >= 0) Call(ctx, 0x8002F7A4, {kMap, object, 0, 120, 0});    // SetMapObjAnim
    }
}

// The lasting state of everybody who was here before us, again and again until this level has caught up.
void CatchUp(CpuContext* ctx, const Friend& f) {
    for (const Latch& l : kLatches)
        if (!In(g_scene, l.scene)) {                  // a room we are not in: it opens that way when we get there
            if (SameStage(g_scene, l.scene) && (f.stage[l.index] & l.when) == l.when) SetStage(l.index, Stage(l.index) | l.when | l.set);
        } else if (g_scene == "city_1" && l.index == 6 && (f.stage[6] & l.when) == l.when && CitySeals(l.when)) {
            continue;
        } else if ( (f.stage[l.index] & l.when) == l.when && (Stage(l.index) & l.when) != l.when) { Note("catches up, " + std::to_string(l.index) + ": " + std::to_string(l.when)); SetStage(l.index, Stage(l.index) | l.set); if (g_scene == "city_1" && l.index == 5) CityDoors(ctx, l.set & 7); }
    if (g_scene == "desert_0" && f.extra > int16_t(Mem::Read16(kRiddle))) Mem::Write16(kRiddle, uint16_t(std::min(f.extra, 9)));
    if (g_scene.rfind("gigas_", 0) == 0) Things([&](uint32_t o, int r, const Key& key) {
        if (kRules[r].way != Way::Tribe || key.second < 0 || key.second > 30 || !(f.extra & 1 << key.second) || Get(o, 14) == 2) return;
        Note("catches up, " + Text(key));
        Put(o, 17, 27); Put(o, 14, 1);
    });
    if (g_scene == "mine_0") {
        uint32_t cart = 0;
        std::vector<uint32_t> crates;
        Things([&](uint32_t o, int r, const Key& key) {
            if (kRules[r].way == Way::Cart) cart = o;
            if (kRules[r].way == Way::Crate && key.second > 5 && key.second < 31 && (f.stage[2] & 1 << key.second) && !(Stage(2) & 1 << key.second) && Get(o, 17)) crates.push_back(o);
        });
        if (cart && Get(cart, 5) == 0 && (f.stage[5] || f.stage[6]) && !Stage(4) && !Stage(5) && !Stage(6)) SetCart(cart, f);
        if (cart) for (const uint32_t crate : crates) {              // only a rolling cart breaks them
            const int was = Get(cart, 5);
            Note("catches up, crate " + std::to_string(Get(crate, 0)));
            Put(cart, 5, 1000);
            ScriptCall(ctx, crate, "onPushWoodbox", {Mem::Read16(cart + kId), 0});
            Put(cart, 5, was);
        }
    }
    // The goblins walk by themselves; how far they are is kept there, too.
    if (g_scene == "lava_1") Things([&](uint32_t o, int r, const Key& key) {
        if (kRules[r].way != Way::Goblin || key.second < 0 || key.second > 2) return;
        const float there = float(f.stage[key.second + 1]) / 10000;
        if (there > GetF(ScriptVar(o, 21)) + 25) PutF(ScriptVar(o, 21), there);
    });
    if (g_scene == "river_0") for (const int i : {3, 4}) if (f.stage[i] >= 3 && Stage(i) < 3) SetStage(i, 3);
    if (g_scene == "magic_0" && f.stage[0] && !Stage(0) && !Mem::Read32(ScriptGlobal(2042))) { Mem::Write32(ScriptGlobal(2040), 2); Mem::Write32(ScriptGlobal(2041), 1); }
    for (const Bits& b : kSingleBits) if (SameStage(g_scene, b.scene)) SetStage(b.index, Stage(b.index) | (f.stage[b.index] & (((1 << b.count) - 1) << b.bit)));
    for (const Bits& b : kSwitchBits) {
        if (g_scene != b.scene) {
            if (SameStage(g_scene, b.scene)) SetStage(b.index, Stage(b.index) | (f.stage[b.index] & (((1 << b.count) - 1) << b.bit)));
            continue;
        }
        for (int i = 0; i < b.count; ++i) {
            const int bit = 1 << (b.bit + i);
            if (!(f.stage[b.index] & bit) || (Stage(b.index) & bit)) continue;
            Things([&](uint32_t o, int r, const Key& key) {
                if (kRules[r].way != Way::Switch || key.second != b.first + i || Get(o, 5) != 0) return;
                Note("catches up, switch " + std::to_string(key.second));
                if (g_scene == "meteo_1") Put(o, 22, 1);          // there it takes several blows, this is the last one
                Put(o, 5, key.second); g_fired[o] = key.second;
            });
        }
    }
}

// Lifts and jumping mushrooms: with friends here the script's own count of heads is replaced by one that has everybody.
void RideFrame(uint32_t o, const Key& key, const Scene& around, Json& started) {
    const bool lift = kRules[key.first].var == 18;
    const int need = int32_t(Mem::Read32(ScriptGlobal(kPlayers))) + 1, count = kRules[key.first].var;
    Ride& ride = g_rides[key];
    const bool going = lift ? Get(o, 18) == need && Get(o, 19) == 0 : Get(o, 14) == need && Mem::Read32(ScriptGlobal(2034)) == 1;
    if (going != ride.going) {
        ride.going = going;
        if (going && g_now > ride.goUntil) { started.Add(List({key.first, key.second})); Note(Text(key) + " leaves"); }
        if (going) ride.goUntil = -1000;
    }
    if (going) return;
    if (ride.since == 0) ride.since = g_now;
    if (around.host == around.me || around.host.empty() || g_now - ride.since > 250) ride.known = true;
    if (lift && !ride.known) { ride.goUntil = -1000; Put(o, count, 0); return; }       // it would take us to the other floor than the friends
    if (!lift && ((key.second == 6 && Mem::Read32(ScriptGlobal(2033)) == 9) || (key.second == 0 && Mem::Read32(ScriptGlobal(2033)) == 0))) return;
    const auto mine = g_on.find(key);
    int here = 0, down = 0;
    bool chalice = false, all = true;
    const uint32_t cup = Mem::Read32(kChalice);
    float level = Valid(cup) ? GetF(cup + kAt + 4) : 0;
    for (int i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        if (!p || Moogle(i)) continue;
        if (!Stands(p)) {               // the script counts those lying next to the middle by itself
            const float x = GetF(ScriptVar(o, lift ? 22 + i : 35)), z = GetF(ScriptVar(o, lift ? 26 + i : 37));
            if (std::hypot(GetF(p + kAt) - x, GetF(p + kAt + 8) - z) < (lift ? 10 : 18)) ++down;
            continue;
        }
        const bool on = mine != g_on.end() && mine->second.count(i) && g_now - mine->second.at(i) < 4;
        all &= on; here += on;
        // A mushroom throws everything equally far: who carries the chalice has to be on it, or he lands beside the ledge and falls out of the level.
        const bool aboard = Valid(cup) && (lift ? std::hypot(GetF(p + kAt) - GetF(cup + kAt), GetF(p + kAt + 8) - GetF(cup + kAt + 8)) < 35
                                              : std::hypot(GetF(ScriptVar(o, 35)) - GetF(cup + kAt), GetF(ScriptVar(o, 37)) - GetF(cup + kAt + 8)) < 18 && ChaliceHeld());
        chalice |= on && aboard;
        if (on) level = GetF(p + kAt + 4);
    }
    for (const Traveller& t : around.others) {
        if (t.caravan != around.caravan) continue;
        const auto f = g_friends.find(t.id);
        if (f == g_friends.end()) { all = false; continue; }
        if (!f->second.stood && g_now - f->second.since < 250) all = false;      // has only just come, and does not stand yet
        const auto on = f->second.on.find(key);
        int there = 0;
        if (on != f->second.on.end()) for (const int who : on->second) there += who < kChaliceMark;
        all &= there >= f->second.alive; here += there;
        chalice |= on != f->second.on.end() && on->second.count(kChaliceMark);
    }
    // The moogle stops some way from whom he follows, often beside the mushroom. While everybody waits on it he comes the rest of the way, and stays.
    ride.ready = !lift && all && here > 0 ? ride.ready + 1 : 0;
    if (ride.ready > kGameRate && Valid(cup) && mine != g_on.end())
        if (const float x = GetF(ScriptVar(o, 35)), z = GetF(ScriptVar(o, 37)); std::hypot(GetF(cup + kAt) - x, GetF(cup + kAt + 8) - z) < 70) MoogleTo(x, level, z, 60.0f / kGameRate);
    const bool go = g_now < ride.goUntil || (all && here > 0 && chalice);
    if (g_now < ride.goUntil && lift) Put(o, 19, 1);
    if (go) Put(o, count, need - down); else if (here > 0 && !lift) Put(o, count, 1); else Put(o, count, 0);
}

} // namespace LevelCode

// Dice decide who carries fort_0's keys, which of the city's chests bite and how the last dungeon looks. All PCs of a caravan have to throw the same.
int LevelDice(int below) {
    using namespace LevelCode;
    if (below < 0 || below > kDiaryRows) return -1;
    const std::string scene = SceneName();
    if (scene == "last_5" && below == int32_t(Mem::Read32(ScriptGlobal(kDiary + kDiaryRows)))) FillDiary();
    if (below < 2 || below > 4) return -1;
    if (scene != g_diceScene) { g_diceScene = scene; g_dice = 0; }
    int which = 0;
    if (below == 3 && scene == "fort_0" && Stage(6) == 0) which = 0;
    else if ((below == 2 && scene == "city_0" && g_dice < 4) || (below == 4 && scene == "city_1" && g_dice < 1) || (below == 4 && scene.rfind("last_", 0) == 0)) which = ++g_dice;
    else return -1;
    const View v = Look();
    if (v.caravan.id.empty()) return -1;
    uint32_t h = 2166136261u;
    for (const char c : v.caravan.id + std::to_string(v.caravan.year) + (which ? scene + std::to_string(which) : "")) h = (h ^ uint8_t(c)) * 16777619u;
    if (which) Note("dice " + std::to_string(which) + ": " + std::to_string((h >> 8) % uint32_t(below)));
    return int((h >> 8) % uint32_t(below));
}

void LevelForget() { for (int i = 0; i < 8; ++i) LevelCode::SetStage(i, 0); }

void LevelGone() {
    using namespace LevelCode;
    g_scene.clear(); g_classes.clear(); g_on.clear(); g_said.clear(); g_friends.clear(); g_fired.clear(); g_rides.clear(); g_was.clear(); g_struck.clear(); g_deaf.clear();
    g_saidAt = g_stageAt = -1000; g_company = 0; g_shared = false;
    g_sign = g_signSaid = -1; g_mio = 0; g_wasStory = true; g_diceScene.clear();
}

void LevelHear(CpuContext* ctx, const Told& told) {
    using namespace LevelCode;
    const Json& m = (*told.what)["lv"];
    if (!g_shared || LevelEnding() || (m["n"].Int() == 0 && m["t"].Items().empty() && m["r"].Items().empty() && m["v"].Items().empty() && m["k"].Items().empty() && m["s"].Items().empty() && m["g"].Int() == 0 && m["q"].Items().empty())) return;
    Friend& f = g_friends[told.from];
    if (m["n"].Int() > 0) {
        f.on.clear(); f.heard = g_now; f.alive = int(std::clamp<int64_t>(m["n"].Int() - 1, 0, 4));
        if (f.since == 0) f.since = g_now;
        f.stood |= f.alive > 0;
        for (const Json& row : m["p"].Items()) if (const std::vector<Json>& v = row.Items(); v.size() >= 3 && f.on.size() < 16) f.on[{int(v[0].Int()), int(v[1].Int())}].insert(int(v[2].Int()));
    }
    if (const std::vector<Json>& s = m["s"].Items(); s.size() >= 8) { f.told = true; for (int i = 0; i < 8; ++i) f.stage[i] = StageFromFriends(g_scene, i, int(s[size_t(i)].Int())); if (s.size() > 8) f.extra = int(s[8].Int()); }
    if (m["g"].Int() > 0) g_sign = int(m["g"].Int() - 1) & 3;
    if (!InStory()) Ask(m["q"].Items());
    for (const Json& stone : m["k"].Items()) if (g_deaf.size() < 8) g_deaf[int(stone.Int())] = g_now + 3 * kGameRate;
    for (const Json& row : m["v"].Items())
        if (const std::vector<Json>& v = row.Items(); g_scene == "desert_0" && v.size() >= 3)
            if (const int i = int(v[0].Int()); (i == 2 || i == 4) && Stage(i) == int(v[1].Int())) { SetStage(i, int(v[2].Int())); g_was = {Stage(2), Stage(4)}; }
    for (const Json& row : m["t"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 3) continue;
        const Key key(int(v[0].Int()), int(v[1].Int()));
        Things([&](uint32_t o, int, const Key& k) { if (k == key) Fire(ctx, o, key, v); });
    }
    for (const Json& row : m["r"].Items())
        if (const std::vector<Json>& v = row.Items(); v.size() >= 2) if (Ride& r = g_rides[{int(v[0].Int()), int(v[1].Int())}]; !r.going) { r.goUntil = g_now + 100; Note("a friend's ride leaves"); }
}

void LevelFrame(CpuContext* ctx, const Scene& around, const std::string& area) {
    using namespace LevelCode;
    ++g_now;
    if (LevelEnding()) return;
    if (!g_shared) {
        const std::string scene = SceneName(), thrown = g_diceScene;
        LevelGone();
        g_diceScene = thrown;                        // the scene has thrown its dice before its first frame
        g_scene = scene; g_shared = true; g_stageAt = g_now;
        for (int r = 0; r < int(std::size(kRules)); ++r)
            if (In(scene, kRules[r].scene)) if (const int c = ScriptClass(kRules[r].name); c >= 0) g_classes[c] = r;
    }
    Json out;
    bool any = false;

    Json fired = Json::List(), started = Json::List();
    Things([&](uint32_t o, int r, const Key& key) {
        const Way way = kRules[r].way;
        if (way == Way::Ride) { RideFrame(o, key, around, started); return; }
        if (way != Way::Switch && way != Way::Cart && way != Way::Goblin && way != Way::Riddle && way != Way::Mio) return;
        const int now = Get(o, 5);
        const auto [it, fresh] = g_fired.try_emplace(o, now);
        if (const int before = std::exchange(it->second, now); fresh || before == now || now == 0) return;
        if ((way == Way::Cart && now != 1000) || (way == Way::Goblin && now != 1001) || (way == Way::Riddle && (now < 201 || now > 207))) return;
        if (way == Way::Mio && (g_wasStory || std::find(std::begin(kMioScenes), std::end(kMioScenes), now) == std::end(kMioScenes))) return;
        Json row = List({key.first, key.second, now});
        if (way == Way::Cart) for (const float f : {GetF(o + kAt) * 100, GetF(o + kAt + 8) * 100, GetF(o + kTurnAt) * 1000, GetF(ScriptVar(o, 14)) * 100}) row.Add(int64_t(std::lround(f)));
        if (way == Way::Riddle) for (const int v : {int(int16_t(Mem::Read16(kRiddle))), Stage(4), Stage(2)}) row.Add(int64_t(v));
        fired.Add(std::move(row));
        Note(Text(key) + " set off (" + std::to_string(now) + ")");
    });
    if (!fired.Items().empty()) { out.Set("t", std::move(fired)); any = true; }
    if (!started.Items().empty()) { out.Set("r", std::move(started)); any = true; }

    if (g_scene == "desert_0") {
        // They have to be struck in the right order, and one blow must not count twice: that is why a stone is deaf for a while
        // after it. A friend's spell is seen here, too, and strikes our stone when the friend's own has long been counted.
        Json stones = Json::List();
        Things([&](uint32_t o, int r, const Key& key) {
            if (kRules[r].way != Way::Switch || key.second < 14010 || key.second > 14012) return;
            if (const auto d = g_deaf.find(key.second); d != g_deaf.end() && g_now < d->second) { Put(o, 26, 1); g_struck[key.second] = 1; return; }
            const int now = Get(o, 26);
            if (std::exchange(g_struck[key.second], now) == 0 && now != 0) stones.Add(int64_t(key.second));
        });
        if (!stones.Items().empty()) { out.Set("k", std::move(stones)); any = true; }
        if (g_was.size() != 2) g_was = {Stage(2), Stage(4)};
        Json changed = Json::List();
        for (const int i : {2, 4}) if (int& was = g_was[size_t(i / 2 - 1)]; was != Stage(i)) { changed.Add(List({i, was, Stage(i)})); was = Stage(i); }
        if (!changed.Items().empty()) { out.Set("v", std::move(changed)); any = true; }
    }

    const bool hosts = around.host == around.me;
    if (const uint32_t sign = Sign()) {
        if (hosts) {
            if (const int face = Face(sign); face != g_signSaid || g_now % 50 == 0) { g_signSaid = face; out.Set("g", int64_t(face + 1)); any = true; }
        } else if (g_sign >= 0) {                                    // the host's sign tells the time
            if (Face(sign) != g_sign) { Put(sign, 15, g_sign); Put(sign, 14, 100000); } else Put(sign, 14, 0);
        }
    }
    if (g_scene.rfind("last_", 0) == 0) {
        if (hosts && !InStory() && g_now % 50 == 0) { out.Set("q", Questions()); any = true; }
        if (g_mio && g_now > g_mioUntil) g_mio = 0;
        if (g_mio && !InStory()) Things([&](uint32_t o, int r, const Key&) {
            if (kRules[r].way != Way::Mio || g_mio == 0) return;
            const int scene = std::exchange(g_mio, 0);
            if (Get(o, 5) == scene) return;
            Note("a friend talks to Mio, scene " + std::to_string(scene));
            ScriptCall(ctx, o, "setPRGEventDirector", {uint32_t(scene)});
            g_fired[o] = scene;
        });
    }
    g_wasStory = InStory();

    // What our players stand on: when it changes, and now and then so that a lost friend does not stand there for ever.
    int alive = 0;
    for (int i = 0; i < 4; ++i) if (const uint32_t p = Player(i); p && !Moogle(i) && Stands(p)) ++alive;
    std::map<Key, std::set<int>> on;
    for (const auto& [key, who] : g_on) {
        if (kRules[key.first].way == Way::Ride && kRules[key.first].var == 18) if (const auto ride = g_rides.find(key); ride == g_rides.end() || !ride->second.known) continue;       // the friends' lift waits for us
        for (const auto& [i, when] : who) if (g_now - when < 4) on[key].insert(i);
    }
    if (on != g_said || alive != g_alive || (!on.empty() && g_now - g_saidAt > 12) || g_now - g_saidAt > 250) {
        g_said = on; g_alive = alive; g_saidAt = g_now;
        Json rows = Json::List();
        for (const auto& [key, who] : on) for (const int i : who) rows.Add(List({key.first, key.second, i}));
        out.Set("n", int64_t(alive + 1)).Set("p", std::move(rows)); any = true;
    }

    size_t company = 0;
    for (const Traveller& t : around.others) if (t.caravan == around.caravan) company = company * 31 + std::hash<std::string>()(t.id);
    const int plates = PlatesDown();
    for (int i = 0; i < 8; ++i) company = company * 1000003 + size_t(uint32_t(Stage(i)));
    company = company * 1000003 + size_t(plates);
    if (g_now - g_stageAt > (company != g_company ? 20 : 100)) {
        g_company = company; g_stageAt = g_now;
        Json s = Json::List();
        for (int i = 0; i < 8; ++i) s.Add(StageForFriends(g_scene, i, Stage(i)));
        if (g_scene == "desert_0") s.Add(int64_t(int16_t(Mem::Read16(kRiddle))));
        else s.Add(int64_t(plates));
        out.Set("s", std::move(s)); any = true;
    }
    if (any) Tell(Json().Set("a", area).Set("lv", std::move(out)));

    std::erase_if(g_friends, [&](const auto& f) { return std::none_of(around.others.begin(), around.others.end(), [&](const Traveller& t) { return t.id == f.first; }); });
    if (g_now % 25 == 0) for (const auto& [id, f] : g_friends) if (f.told) { CatchUp(ctx, f); if (id == around.host && g_scene == "cave_0") LevelLifts(ctx, f); if (id == around.host && g_scene == "mine_0") LevelCart(f); if (id == around.host && g_scene == "city_2") BossSeals(f); }

    // Our friends stand on things too.
    Things([&](uint32_t o, int r, const Key& key) {
        const Way way = kRules[r].way;
        const bool light = way == Way::Switch && g_scene == "meteo_1";
        if (way != Way::Push && way != Way::Weight && way != Way::Tribe && !light) return;
        for (const auto& [id, f] : g_friends) {
            const auto it = f.on.find(key);
            if (it == f.on.end() || g_now - f.heard > 40) continue;
            for (const int who : it->second) {
                const uint32_t body = who == kChaliceMark ? Mem::Read32(kChalice) : Player(0);
                if (!Valid(body)) continue;
                if (way == Way::Tribe) { if (Get(o, 14) == 0) Put(o, 14, 1); continue; }
                if (way == Way::Weight) { if (who != kChaliceMark) Put(o, kRules[r].var, Get(o, kRules[r].var) + 1); continue; }
                g_passing = true;
                Call(ctx, 0x8010B1A8, {o, body, 0});
                g_passing = false;
            }
        }
    });
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_push_8010b1a8(CpuContext* ctx) {
    using namespace LevelCode;
    if (g_shared && !g_passing) {
        const uint32_t self = ctx->gpr[3], other = ctx->gpr[4];
        if (const int r = Alive(self) ? RuleOf(self) : -1; r >= 0) {
            int who = -1;
            for (int i = 0; i < 4; ++i) if (Player(i) == other) who = i;
            const Key key(r, NumberOf(r, self));
            const uint32_t cup = Mem::Read32(kChalice);
            if (other == cup) who = kChaliceMark;
            // The chalice itself has no feet; on a lift it is there with whoever carries it.
            if (who >= 0 && kRules[r].way == Way::Ride && who < kChaliceMark && Mem::Read32(other + kCarries) == cup) g_on[key][kChaliceMark] = g_now;
            // Only the right tribe moves the giants' plates: that is looked at here, where he plays.
            const uint32_t sign = kRules[r].way == Way::Tribe ? Sign() : 0;
            const bool counts = kRules[r].way != Way::Tribe || (sign && who >= 0 && who < kChaliceMark && Stands(other) && Get(other, 1) / 2 == kSignTribe[Face(sign)]);
            if (who >= 0 && !Moogle(who) && counts) g_on[key][who] = g_now;
            if (who >= 0 && who < kChaliceMark && kRules[r].way == Way::Ride) return;
        }
    }
    func_8010B1A8(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8010B1A8, online_push_8010b1a8, "online_push_8010b1a8");

#endif // RECOMP_PROJECT_FFCC
