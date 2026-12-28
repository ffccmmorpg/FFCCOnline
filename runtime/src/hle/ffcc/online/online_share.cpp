#include "online_share.h"

#include "online_draw.h"
#include "online_json.h"
#include "online_monsters.h"
#include "online_map.h"
#include "online_people.h"
#include "online_talk.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <tuple>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_80125650(CpuContext* ctx);   // CGItemObj::carry(player, how, frames)
extern "C" void func_8011A94C(CpuContext* ctx);   // CGPartyObj::gpmMove: what the moogle does
extern "C" void func_8007BE74(CpuContext* ctx);   // CGObject::PutDropItem
extern "C" void func_801259E4(CpuContext* ctx);   // CGItemObj::CreateFromScript(mode, flags, item, owner, angle, ccfs)
extern "C" void func_8010CBC8(CpuContext* ctx);   // CGCharaObj::putParticleFromItem(item, step, slot, position)
extern "C" void func_8006A1B0(CpuContext* ctx);   // CFlatRuntime2::SetParticleWorkParam(item, source)
extern "C" void func_8010D700(CpuContext* ctx);   // CGCharaObj::onDamage(source, item, collider, kind, position)
extern "C" void func_8010B9B8(CpuContext* ctx);   // CGCharaObj::combi2: finds spells cast together
extern "C" void func_8009D69C(CpuContext* ctx);   // CMesMenu::onCalc: a message window
extern "C" void func_800143A4(CpuContext* ctx);   // CGame::GetTargetCursor(player, Vec&, Vec&)

namespace FfccOnline {
namespace ShareCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kMonsters = kGameAt + 0xC5D0, kChalice = kGameAt + 0xC7D0;
constexpr uint32_t kOnePlayer = kGameAt + 8, kElement = kGameAt + 8 + 0x10B4;
constexpr uint32_t kFlat = 0x80299F60u, kFirst = kFlat + 0x8CC, kItems = 0x802BDD80u, kItemsEnd = kItems + 0xAF80, kMoogle = 0x803001D8u;
constexpr uint32_t kNext = 0x24, kVars = 0x10, kClass = 0x14, kId = 0x30, kFlags = 0x38;                    // CFlatRuntime::CObject
constexpr uint32_t kWorkOf = 0x58, kFall = 0x104, kAt = 0x15C, kWas = 0x168, kTurnAt = 0x1A8, kTurnGoal = 0x1B4, kSolid = 0x1C0;
constexpr uint32_t kKind = 0x500, kNumber = 0x504, kDrops = 0x510, kStateNow = 0x520, kSub = 0x52C, kSubFrame = 0x530, kOwner = 0x550;
constexpr uint32_t kSpell = 0x560, kReleased = 0x660, kAiming = 0x668, kAimAt = 0x66C, kSword = 0x684, kTogether = 0x698, kSwordMode = 0x69C;
constexpr uint32_t kLinks = 0x6A8, kLink = 0x6AC, kCarries = 0x6F0, kPlayerSize = 0x6F8, kWorkSize = 0xC30;
constexpr uint32_t kItemTable = 0xC5A8, kRow = 0x48;            // spells and weapons
constexpr uint32_t kPlayerCarry = 0x8011DA84, kSystemCall = 0x800680B4, kMoveVec = 0x8007DE04;
enum { kChaliceKind = 10, kKeyKind = 12, kPotKind = 13, kBigPotKind = 14, kLockKind = 26, kChestKind = 0xCC };

int g_now = 0, g_entered = 0;
bool g_shared = false, g_replaying = false;
std::string g_me, g_host, g_where;
Json g_out;                         // the next message
bool g_any = false;

struct Replay { bool before = std::exchange(g_replaying, true); ~Replay() { g_replaying = before; } };

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
int64_t Hundred(float f) { return std::isfinite(f) ? int64_t(std::llround(f * 100)) : 0; }
float Part(const Json& j) { return float(std::clamp<int64_t>(j.Int(), -100000000, 100000000)) / 100; }
Json Row(std::initializer_list<int64_t> values) { Json j = Json::List(); for (const int64_t v : values) j.Add(v); return j; }

uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}
uint32_t Place(float x, float y, float z) { const uint32_t v = Scratch() + 0x5300; PutF(v, x); PutF(v + 4, y); PutF(v + 8, z); return v; }

uint32_t Player(uint32_t i) { const uint32_t o = Mem::Read32(kParty + i * 4); return Valid(o) && Valid(Mem::Read32(o + kWorkOf)) ? o : 0; }
bool OnePlayer() { return Mem::Read8(kOnePlayer) != 0; }
uint32_t Moogle() { return OnePlayer() ? Player(1) : 0; }                    // he fills the second place for a single player
int PlayerNumber(uint32_t object) { for (uint32_t i = 0; i < 4; ++i) if (object && Player(i) == object) return int(i); return -1; }

// ---- the script side of an object
uint32_t Global(int n) { return Mem::Read32(kFlat + 0xC) + uint32_t(n) * 4; }
uint32_t Var(uint32_t object, int n) { return Mem::Read32(object + kVars) + uint32_t(n) * 4; }
bool Alive(uint32_t object) { return int16_t(Mem::Read16(object + kClass)) >= 0 && (Mem::Read8(object + kFlags) & 0xC0) == 0 && Valid(Mem::Read32(object + kVars)); }
template <class F> void EveryObject(F f) {
    uint32_t o = Mem::Read32(kFirst + kNext);
    for (int i = 0; i < 600 && Valid(o) && o != kFirst; ++i) { const uint32_t next = Mem::Read32(o + kNext); if (Alive(o)) f(o); o = next; }
}
bool IsItem(uint32_t o) { return o >= kItems && o < kItemsEnd; }
bool IsThing(uint32_t o) { return o >= 0x802AC040u && o < 0x802CA8E0u + 0x1D000; }        // anything with a place in the world
int Kind(uint32_t o) { return int(Mem::Read32(o + kKind)); }
int Number(uint32_t o) { return int(Mem::Read32(o + kNumber)); }

void Script(CpuContext* ctx, uint32_t object, uint32_t kind, uint32_t index, std::initializer_list<uint32_t> args) {
    uint32_t at = Scratch() + 0x5400;
    for (const uint32_t a : args) { Mem::Write32(at, a); at += 4; }
    Call(ctx, kSystemCall, {kFlat, object, kind, index, uint32_t(args.size()), Scratch() + 0x5400, 0});
}
// One of the scripts' own functions, by name ("send_int"); every dungeon numbers them differently.
void Script(CpuContext* ctx, uint32_t object, const std::string& name, std::initializer_list<uint32_t> args) {
    const uint32_t count = Mem::Read32(kFlat + 0x1C), funcs = Mem::Read32(kFlat + 0x20);
    for (uint32_t i = 0; i < count && i < 4000; ++i) {
        const uint32_t f = funcs + i * 0x50;
        size_t n = 0;
        while (n < name.size() && char(Mem::Read8(f + 4 + uint32_t(n))) == name[n]) ++n;
        if (n < name.size() || Mem::Read8(f + 4 + uint32_t(n)) != 0) continue;
        Script(ctx, object, Mem::Read32(f + 0x40), Mem::Read32(f + 0x44), args);
        return;
    }
    RT_LOG(RT_TAG_OS) << "online: no script function " << name << std::endl;
}
std::string ClassName(int i) {
    std::string out;
    for (uint32_t n = 0, at = Mem::Read32(kFlat + 0x18) + uint32_t(i) * 0x22C + 4; n < 28; ++n) if (const char c = char(Mem::Read8(at + n)); c) out += c; else break;
    return out;
}
int ClassNumber(const char* name) {
    const uint32_t count = Mem::Read32(kFlat + 0x14), classes = Mem::Read32(kFlat + 0x18);
    for (uint32_t i = 0; i < count && i < 200; ++i) {
        const uint32_t at = classes + i * 0x22C + 4;
        for (size_t n = 0; ; ++n) { const char c = char(Mem::Read8(at + uint32_t(n))); if (c != name[n]) break; if (!c) return int(i); }
    }
    return -1;
}

void Say(const char* key, Json row) { if (!g_shared) return; Json list = g_out[key]; list.Add(std::move(row)); g_out.Set(key, std::move(list)); g_any = true; }

void Note(const std::string& what);

// ---- things to carry: the chalice, keys and pots
struct Heavy {
    uint32_t object = 0;
    std::string keeper;             // empty: nobody has touched it; it then belongs to whoever came first
    int64_t claim = 0;
    bool known = false, marked = false;      // marked: we keep our own players from taking it while a friend has it
    int carrier = 0, slot = 0;               // 0 lies there, 1 the moogle, 2 a player, 3 a broken pot
    float x = 0, y = 0, z = 0, turn = 0;
    int sentAt = -1000;
    float sentX = 0, sentZ = 0;
    int sentCarrier = -1;
};
std::map<int, Heavy> g_heavy;
bool g_moogleTold = false;
float g_moogle[4];
bool g_moogleOrder = false;         // what the moogle was told to do, as this PC last set it

bool IsHeavy(int kind) { return kind == kChaliceKind || kind == kKeyKind || kind == kPotKind || kind == kBigPotKind; }
int HeavyKey(uint32_t o) { return Kind(o) == kChaliceKind ? kChaliceKind * 1000 : Kind(o) * 1000 + Number(o); }
bool IsPot(uint32_t o) { return Kind(o) == kPotKind || Kind(o) == kBigPotKind; }
bool Broken(uint32_t o) { return IsPot(o) && Mem::Read32(o + kStateNow) == 0x1F; }        // what was in it lies on the ground
bool Mine(const Heavy& h) { return h.keeper == g_me || (h.keeper.empty() && g_host == g_me); }
Heavy* ChaliceNow() { const auto it = g_heavy.find(kChaliceKind * 1000); return it != g_heavy.end() && it->second.object ? &it->second : nullptr; }
bool ChaliceFollows() { const Heavy* h = g_shared ? ChaliceNow() : nullptr; return h && h->known && !Mine(*h); }
bool InUse(uint32_t o) { const uint32_t m5 = Mem::Read32(Var(o, 5)); return Kind(o) == kKeyKind && (m5 == 306 || m5 == 78 || m5 == 64); }   // in a lock, or not found yet

void Claim(int key, Heavy& h) {
    h.keeper = g_me; ++h.claim; h.known = false; h.marked = false; h.sentAt = -1000;
    RT_LOG(RT_TAG_OS) << "online: this PC keeps thing " << key << std::endl;
}
void Unmark(Heavy& h) { if (std::exchange(h.marked, false) && h.object) Mem::Write32(h.object + kOwner, 0); }
void Drop(CpuContext* ctx, uint32_t player) {
    Replay r;
    Call(ctx, kPlayerCarry, {player, 1, 0, 1});
    if (const int n = PlayerNumber(player); n >= 0) { Mem::Write32(Global(6 + n), 0); Mem::Write32(Global(10 + n), 0); }
}
uint32_t CarrierOf(uint32_t object) { for (uint32_t i = 0; i < 4; ++i) if (const uint32_t p = Player(i); p && Mem::Read32(p + kCarries) == object) return p; return 0; }
void PutAt(uint32_t o, float x, float y, float z) {
    PutF(o + kAt, x); PutF(o + kAt + 4, y); PutF(o + kAt + 8, z);
    PutF(o + kWas, x); PutF(o + kWas + 4, y); PutF(o + kWas + 8, z);
    for (uint32_t i = 0; i < 3; ++i) PutF(o + kFall + i * 4, 0);
}

void HearHeavy(CpuContext* ctx, const std::string& from, const std::vector<Json>& v) {
    if (v.size() < 9) return;
    const int key = int(v[0].Int());
    if (!IsHeavy(key / 1000)) return;
    Heavy& h = g_heavy[key];
    const int64_t claim = v[1].Int();
    const std::string has = h.keeper.empty() ? g_host : h.keeper;
    if (claim < h.claim) return;
    if (claim == h.claim && !has.empty() && from != has && (claim == 0 || from > has)) return;      // both at the same moment: every PC picks the same one
    h.keeper = from; h.claim = claim; h.known = true;
    h.carrier = int(std::clamp<int64_t>(v[2].Int(), 0, 3)); h.slot = int(std::clamp<int64_t>(v[3].Int(), 0, 3));
    h.x = Part(v[4]); h.y = Part(v[5]); h.z = Part(v[6]); h.turn = Part(v[7]);
    if (key != kChaliceKind * 1000 || !h.object) return;
    if (const uint32_t element = uint32_t(v[8].Int()); element != Mem::Read32(kElement) && (element == 1 || element == 2 || element == 4 || element == 8 || element == 16)) {
        Mem::Write32(kElement, element);
        Script(ctx, h.object, "send_intCarryItem", {81, 1});
    }
    g_moogleTold = v.size() >= 13;
    if (g_moogleTold) for (int i = 0; i < 4; ++i) g_moogle[i] = Part(v[size_t(9 + i)]);
}

void Follow(CpuContext* ctx, int key, Heavy& h) {
    const uint32_t o = h.object, moogle = Moogle();
    uint32_t mine = CarrierOf(o);
    const bool his = key == kChaliceKind * 1000 && h.carrier == 1 && moogle;
    if (Broken(o)) return;
    if (mine && !(his && mine == moogle)) { Drop(ctx, mine); mine = 0; }
    if (his) {
        h.marked = false;
        if (!mine) { Mem::Write32(o + kOwner, 0); Replay r; Call(ctx, kPlayerCarry, {moogle, 0, o, 1}); }
        return;
    }
    if (h.carrier == 3) {
        Unmark(h);
        if (!IsPot(o)) return;
        PutAt(o, h.x, h.y, h.z);
        Replay r; Call(ctx, 0x80127838, {o, 0x1F, 0, 0});
        Note("pot " + std::to_string(key) + " breaks");
        return;
    }
    if (h.carrier != 0) {
        if (!h.marked || !Mem::Read32(o + kOwner)) { Mem::Write32(o + kOwner, Player(0)); h.marked = true; }
        float hand[3] = {h.x, h.y, h.z};
        if (h.carrier == 2) FriendHand(h.keeper, h.slot, hand);
        PutAt(o, hand[0], hand[1], hand[2]);
        PutF(o + kTurnGoal, h.turn); PutF(o + kTurnAt, h.turn);
        return;
    }
    Unmark(h);
    const float dx = h.x - GetF(o + kAt), dy = h.y - GetF(o + kAt + 4), dz = h.z - GetF(o + kAt + 8);
    if (const float gap = std::hypot(dx, dy, dz); gap > 0.5f) { const float t = gap > 60 ? 1.0f : 0.35f; PutAt(o, h.x - dx * (1 - t), h.y - dy * (1 - t), h.z - dz * (1 - t)); }
}

void HeavyFrame(CpuContext* ctx, const Scene& around) {
    for (auto& [key, h] : g_heavy) h.object = 0;
    EveryObject([](uint32_t o) { if (IsItem(o) && IsHeavy(Kind(o))) g_heavy[HeavyKey(o)].object = o; });
    for (auto& [key, h] : g_heavy) {
        if (!h.object) { h.marked = false; continue; }
        const bool chalice = key == kChaliceKind * 1000;
        if (!h.keeper.empty() && h.keeper != g_me && std::none_of(around.others.begin(), around.others.end(), [&](const Traveller& t) { return t.id == h.keeper; })) {
            Unmark(h);               // whoever had it is gone: it stays where it was
            h.keeper.clear(); h.known = false;
            if (g_host == g_me) Claim(key, h);
        }
        const uint32_t moogle = chalice ? Moogle() : 0;
        if (moogle && !Mine(h) && h.known) {
            // Our player has just given the moogle an order: from now on this PC decides.
            if (const bool order = (Mem::Read8(kMoogle) & 0x80) != 0; order != g_moogleOrder) { g_moogleOrder = order; Unmark(h); Claim(key, h); }
        }
        if (!Mine(h)) {
            if (h.known && !InUse(h.object)) Follow(ctx, key, h);
            if (moogle) { const bool idle = CarrierOf(h.object) != moogle; Mem::Write8(kMoogle, uint8_t((Mem::Read8(kMoogle) & 0x7F) | (idle ? 0x80 : 0))); g_moogleOrder = idle; }
            continue;
        }
        if (moogle) g_moogleOrder = (Mem::Read8(kMoogle) & 0x80) != 0;
        if (InUse(h.object)) continue;
        const uint32_t who = CarrierOf(h.object);
        const int carrier = Broken(h.object) ? 3 : !who ? 0 : who == moogle ? 1 : 2;
        const uint32_t watch = moogle ? moogle : h.object;
        const float x = GetF(h.object + kAt), z = GetF(h.object + kAt + 8), wx = GetF(watch + kAt) + x, wz = GetF(watch + kAt + 8) + z;
        const bool moved = carrier != h.sentCarrier || std::hypot(wx - h.sentX, wz - h.sentZ) > 0.3f;
        if (g_now - h.sentAt < (carrier != h.sentCarrier ? 0 : moved ? 2 : chalice ? 20 : 75)) continue;
        h.sentAt = g_now; h.sentX = wx; h.sentZ = wz; h.sentCarrier = carrier;
        Json row = Row({key, h.claim, carrier, std::max(0, PlayerNumber(who)), Hundred(x), Hundred(GetF(h.object + kAt + 4)), Hundred(z), Hundred(GetF(h.object + kTurnAt)),
                        chalice ? int64_t(Mem::Read32(kElement)) : 0});
        if (moogle) for (const uint32_t at : {kAt, kAt + 4, kAt + 8, kTurnAt}) row.Add(Hundred(GetF(moogle + at)));
        Say("h", std::move(row));
    }
}

// ---- loot: the host's list counts. Things fall everywhere at once and are picked up without waiting; the host says
// who was first, and whoever was not gives it back. Now and then, and to everybody who arrives, it sends the list.
struct Loot { std::string key; uint32_t id; int mode, item, born; };
struct Grab { int mode, item, when; uint32_t player; };      // player: which of ours has it
std::map<uint32_t, Loot> g_loot;                // by object
std::map<std::string, int> g_takenEarly;        // taken by a friend before it fell here
std::string g_source;                           // what is dropping things right now
int g_dropped = 0, g_putDown = 0;
struct Winner { std::string who; int when; };
std::map<std::string, Winner> g_winners;        // on the host's PC: who has got what
std::map<std::string, Grab> g_grabs;            // ours, until the host has agreed
std::map<std::string, int> g_gone, g_missing;   // taken lately; on the host's list, but not fallen here yet
size_t g_lootTo = 0;
int g_lootAt = 0;

std::string ChestKey(uint32_t o) { return "c" + std::to_string(std::lround(GetF(o + kAt))) + "," + std::to_string(std::lround(GetF(o + kAt + 8))); }
std::string SourceKey(uint32_t o) {
    for (uint32_t i = 0; i < 64; ++i) if (Mem::Read32(kMonsters + i * 4) == o) return "m" + std::to_string(MonsterName(int(i)));
    return Kind(o) == kChestKind ? ChestKey(o) : "o" + std::to_string(Mem::Read16(o + kId));
}
void Vanish(CpuContext* ctx, uint32_t o) {
    Replay r;
    PutF(o + 0x4B8, 0.1f); PutF(o + 0x4B4, 0);
    Mem::Write32(o + kSolid, 1);
    Call(ctx, 0x80127838, {o, 9, 0, 0});
}
bool Lies(uint32_t o, const Loot& l) {
    if (!Alive(o) || Mem::Read16(o + kId) != l.id) return false;
    const int state = int32_t(Mem::Read32(o + kStateNow));
    return state != 0xE && state != 9;
}
void Taken(CpuContext* ctx, const std::string& key) {
    g_gone[key] = g_now;
    for (auto it = g_loot.begin(); it != g_loot.end();) {
        const uint32_t o = it->first;
        if (!Alive(o) || Mem::Read16(o + kId) != it->second.id) { it = g_loot.erase(it); continue; }
        if (it->second.key == key) { if (int32_t(Mem::Read32(o + kStateNow)) != 0xE) Vanish(ctx, o); g_loot.erase(it); return; }
        ++it;
    }
    g_takenEarly[key] = g_now;
}
void Remember(CpuContext* ctx, uint32_t o, const std::string& key, int mode, int item) {
    if (!IsItem(o)) return;
    for (const auto& [other, l] : g_loot) if (other != o && l.key == key && Lies(other, l)) { Vanish(ctx, o); return; }       // here already, from the host's list
    if (const auto it = g_takenEarly.find(key); it != g_takenEarly.end()) { const bool fresh = g_now - it->second < 250; g_takenEarly.erase(it); if (fresh) { Vanish(ctx, o); return; } }
    g_loot[o] = {key, Mem::Read16(o + kId), mode, item, g_now};
    g_missing.erase(key);
    if (const auto it = g_gone.find(key); it != g_gone.end() && g_now - it->second > 100) g_gone.erase(it);
}

// A friend was quicker: out of the bag again.
void GiveBack(const Grab& g, const std::string& who) {
    const uint32_t player = Player(g.player);
    if (!player) return;
    const uint32_t work = Mem::Read32(player + kWorkOf);
    constexpr uint32_t kCount = 0xB4, kBag = 0xB6, kArtifacts = 0x1F6, kGil = 0x200, kCommands = 0x204;
    if (g.mode == 2) Mem::Write32(work + kGil, uint32_t(std::max(0, int32_t(Mem::Read32(work + kGil)) - g.item)));
    else if (g.item >= 0x9F && g.item <= 0xFF) {
        for (int i = 3; i >= 0; --i) if (int(Mem::Read16(work + kArtifacts + uint32_t(i) * 2)) == g.item) { Mem::Write16(work + kArtifacts + uint32_t(i) * 2, 0xFFFF); break; }
    } else for (int i = 63; i >= 0; --i) {
        if (int(Mem::Read16(work + kBag + uint32_t(i) * 2)) != g.item) continue;
        Mem::Write16(work + kBag + uint32_t(i) * 2, 0xFFFF);
        Mem::Write16(work + kCount, uint16_t(Mem::Read16(work + kCount) - 1));
        for (uint32_t c = 2; c < 8; ++c) if (int(Mem::Read16(work + kCommands + c * 2)) == i) Mem::Write16(work + kCommands + c * 2, 0xFFFF);
        break;
    }
    ShowNotice(who.empty() ? "A friend was quicker." : who + " was quicker.", 3);
    RT_LOG(RT_TAG_OS) << "online: gave back " << g.item << std::endl;
}
void Award(const std::string& key, const std::string& to) {
    Json row = Json::List();
    row.Add(key); row.Add(to);
    Say("T", std::move(row));
}
// The host's word on who got something.
void HearAward(const std::vector<Json>& v, const Scene& around) {
    if (v.size() < 2) return;
    const auto it = g_grabs.find(v[0].Text());
    if (it == g_grabs.end()) return;
    if (v[1].Text() != g_me) {
        std::string who;
        for (const Traveller& t : around.others) if (t.id == v[1].Text() && !t.actors.empty()) who = t.actors.front().name;
        GiveBack(it->second, who);
    }
    g_grabs.erase(it);
}
void Wants(const std::string& key, const std::string& who) {        // on the host's PC
    // A monster that came back drops things by the same names again: an old answer does not count for them.
    if (const auto old = g_winners.find(key); old != g_winners.end() && g_now - old->second.when > 750) g_winners.erase(old);
    const auto [it, first] = g_winners.emplace(key, Winner{who, g_now});
    Award(key, it->second.who);
}

uint32_t Chest(const std::string& key) {
    uint32_t found = 0;
    EveryObject([&](uint32_t o) { if (IsThing(o) && Kind(o) == kChestKind && ChestKey(o) == key) found = o; });
    return found;
}
void Note(const std::string& what) { static const bool on = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr; if (on) RT_LOG(RT_TAG_OS) << "share: " << what << std::endl; }
void Open(CpuContext* ctx, uint32_t chest) {
    if (Mem::Read32(Var(chest, 5)) == 32) return;
    Script(ctx, chest, "onDamageTreasureBox", {0, 0, 0, 0, 0, 0});
    Note("opened " + ChestKey(chest) + ", now " + std::to_string(Mem::Read32(Var(chest, 5))));
}

// What monsters and chests hold is drawn by lot: the first PC's draw counts for all. Locks open for all, too.
Json Contents() {
    Json rows = Json::List();
    const auto drops = [](Json& row, uint32_t o) { for (uint32_t i = 0; i < 4; ++i) row.Add(int(Mem::Read16(o + kDrops + i * 2))); };
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t o = Mem::Read32(kMonsters + i * 4);
        if (!Valid(o) || !Alive(o)) continue;
        Json row = Row({MonsterName(int(i))}); drops(row, o); rows.Add(std::move(row));
    }
    EveryObject([&](uint32_t o) {
        if (!IsThing(o) || Kind(o) != kChestKind) return;
        Json row = Json::List(); row.Add(ChestKey(o)); drops(row, o); row.Add(Mem::Read32(Var(o, 5)) == 32 ? 1 : 0); rows.Add(std::move(row));
    });
    return rows;
}
void HearContents(CpuContext* ctx, const Json& rows) {
    std::map<std::string, bool> chests;
    for (const Json& row : rows.Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 5) continue;
        const std::string name = v[0].Text();
        const int slot = name.empty() ? MonsterSlot(v[0].Int()) : -1;
        const uint32_t o = name.empty() ? (slot >= 0 ? Mem::Read32(kMonsters + uint32_t(slot) * 4) : 0) : Chest(name);
        if (!name.empty()) chests[name] = v.size() > 5 && v[5].Int();
        if (!Valid(o) || !Alive(o)) continue;
        for (uint32_t i = 0; i < 4; ++i) Mem::Write16(o + kDrops + i * 2, uint16_t(v[1 + i].Int()));
    }
    if (g_now - g_entered > 250) return;
    // Opened before this player came.
    std::vector<uint32_t> empty;
    EveryObject([&](uint32_t o) {
        if (!IsThing(o) || Kind(o) != kChestKind) return;
        const auto it = chests.find(ChestKey(o));
        if (it == chests.end() || it->second) empty.push_back(o);
    });
    for (const uint32_t o : empty) if (Mem::Read32(Var(o, 5)) != 32) { for (uint32_t i = 0; i < 4; ++i) Mem::Write16(o + kDrops + i * 2, 0); Open(ctx, o); }
}

int g_unlocking[8] = {};
void HearLocks(CpuContext* ctx, const std::vector<Json>& v) {
    for (int i = 0; i < 8 && i < int(v.size()); ++i) {
        const int with = int(v[size_t(i)].Int());
        if (with < 100 || with > 163 || Mem::Read32(Global(43 + i)) != 0 || (g_unlocking[i] && g_now - g_unlocking[i] < 300)) continue;
        uint32_t lock = 0, key = 0;
        EveryObject([&](uint32_t o) {
            if (IsThing(o) && Kind(o) == kLockKind && int(Mem::Read32(Var(o, 1))) == i) lock = o;
            if (IsItem(o) && Kind(o) == kKeyKind && Number(o) == with - 100) key = o;
        });
        const uint32_t player = Player(0);
        g_unlocking[i] = g_now;
        if (!lock || !key || !player) continue;
        // The scripts know one way to open a lock: a player puts the key into it.
        if (const uint32_t mine = CarrierOf(key)) Drop(ctx, mine);
        Heavy& h = g_heavy[HeavyKey(key)];
        h.object = key; Unmark(h);
        Mem::Write32(key + kOwner, 0);
        const uint32_t carries = Mem::Read32(player + kCarries), holds = Mem::Read32(Global(6)), which = Mem::Read32(Global(10));
        Mem::Write32(player + kCarries, key);
        Script(ctx, player, 2, 0x14, {5, Mem::Read16(lock + kId)});
        Mem::Write32(player + kCarries, carries);
        Mem::Write32(Global(6), holds); Mem::Write32(Global(10), which);
        RT_LOG(RT_TAG_OS) << "online: a friend opened lock " << i << std::endl;
    }
}

void NewItem(CpuContext* ctx, const std::vector<Json>& v) {
    if (v.size() < 6) return;
    const int mode = int(v[1].Int()), item = int(v[2].Int());
    if ((mode != 0 && mode != 2) || item <= 0 || item > 0x7FFF) return;
    Replay r;
    ctx->fpr[1].d = 0;
    const uint32_t o = Call(ctx, 0x801259E4, {uint32_t(mode), 0, uint32_t(item), 0, 0});
    if (!IsItem(o)) return;
    PutAt(o, Part(v[3]), Part(v[4]), Part(v[5]));
    Remember(ctx, o, v[0].Text(), mode, item);
}

Json LootList() {
    Json rows = Json::List();
    for (const auto& [o, l] : g_loot) {
        if (!Lies(o, l)) continue;
        Json row = Json::List();
        row.Add(l.key); row.Add(l.mode); row.Add(l.item);
        for (uint32_t i = 0; i < 3; ++i) row.Add(Hundred(GetF(o + kAt + i * 4)));
        rows.Add(std::move(row));
    }
    return rows;
}
void HearLoot(CpuContext* ctx, const Json& list) {
    std::map<std::string, const std::vector<Json>*> theirs;
    for (const Json& row : list.Items()) if (row.Items().size() >= 6) theirs[row.Items()[0].Text()] = &row.Items();
    std::vector<uint32_t> away;
    for (auto& [o, l] : g_loot) {
        if (!Lies(o, l)) continue;
        const auto it = theirs.find(l.key);
        if (it == theirs.end()) { if (g_now - l.born > 100) away.push_back(o); continue; }
        const float x = Part((*it->second)[3]), y = Part((*it->second)[4]), z = Part((*it->second)[5]);
        if (g_now - l.born > 50 && std::hypot(x - GetF(o + kAt), z - GetF(o + kAt + 8)) > 3) PutAt(o, x, y, z);
        theirs.erase(it);
    }
    for (const uint32_t o : away) { Note("no longer there: " + g_loot[o].key); Vanish(ctx, o); g_loot.erase(o); }
    for (const auto& [key, row] : theirs) {
        if (const auto it = g_gone.find(key); it != g_gone.end() && g_now - it->second < 250) continue;
        const int since = g_missing.emplace(key, g_now).first->second;
        if (g_now - g_entered > 250 && g_now - since < 75) continue;        // it may still be about to fall here
        Note("from the host's list: " + key);
        NewItem(ctx, *row);
    }
    for (auto it = g_missing.begin(); it != g_missing.end();) if (!theirs.count(it->first)) it = g_missing.erase(it); else ++it;
}
void LootTidy() {
    for (auto it = g_loot.begin(); it != g_loot.end();) {
        Loot& l = it->second;
        if (g_now - l.born < 5) { l.id = Mem::Read16(it->first + kId); ++it; continue; }       // still being made
        if (!Alive(it->first) || Mem::Read16(it->first + kId) != l.id) { Note("loot " + l.key + " is gone: " + std::to_string(l.mode) + "/" + std::to_string(l.item) + (Alive(it->first) ? " id" : " dead") + " after " + std::to_string(g_now - l.born)); it = g_loot.erase(it); } else ++it;
    }
}
void LootFrame(const Scene& around) {
    LootTidy();
    static std::string asked;                       // whom we have told about our grabs
    if (asked != g_host) {
        asked = g_host;
        for (const auto& [key, g] : g_grabs) if (g_host == g_me) { g_winners.emplace(key, Winner{g_me, g_now}); Award(key, g_me); } else Say("t", key);
        if (g_host == g_me) g_grabs.clear();
    }
    for (auto it = g_grabs.begin(); it != g_grabs.end();) if (g_now - it->second.when > 500) it = g_grabs.erase(it); else ++it;
    if (g_host != g_me) { g_lootTo = 0; return; }
    size_t who = 1;
    for (const Traveller& t : around.others) if (t.caravan == around.caravan) who = who * 31 + std::hash<std::string>()(t.id);
    if (g_now - g_entered < 50 || (who == g_lootTo && g_now - g_lootAt < 60)) return;      // a list every 2.4 s
    static bool had = false;
    Json list = LootList();
    const bool any = !list.Items().empty();
    if (!any && !had && who == g_lootTo) return;
    had = any; g_lootTo = who; g_lootAt = g_now;
    g_out.Set("l", Json().Set("i", std::move(list)));
    g_any = true;
}

// ---- leaving through an exit
int g_exitClass = -2, g_left = -1000;
bool g_toldExit = false;
// "World map or back?" comes up at the edge of an area. Whoever leads the way answers for everybody.
constexpr uint32_t kWindowActive = 8, kWindowState = 0xC, kWindowIndex = 0x18, kWindowButtons = 0x3D90, kExitWindow = 9;
std::string g_leader;               // empty: we go on our own
bool g_answered = false;
int g_answer = 0;
uint32_t Exit(int which) {          // -1: the one somebody is walking through
    if (g_exitClass == -2) g_exitClass = ClassNumber("MapJump");
    uint32_t found = 0;
    if (g_exitClass >= 0) EveryObject([&](uint32_t o) {
        if (int16_t(Mem::Read16(o + kClass)) == g_exitClass && (which < 0 ? Mem::Read32(Var(o, 17)) != 0 : int(Mem::Read32(Var(o, 0))) == which)) found = o;
    });
    return found;
}
void Leave(int which, const std::string& leader) {
    const uint32_t exit = Exit(which);
    if (!exit || Exit(-1)) return;
    // The exit's own script walks everybody out and loads what comes next.
    Mem::Write32(Var(exit, 15), 0);
    Mem::Write32(Var(exit, 16), which == 9 ? 15 : uint32_t(11 + which));
    Mem::Write32(Var(exit, 17), 1);
    g_left = g_now; g_toldExit = true; g_leader = leader; g_answered = false;
    ShowNotice("The caravan moves on...", 4);
    RT_LOG(RT_TAG_OS) << "online: leaving with a friend, exit " << which << std::endl;
}

// ---- spells
struct Aim { int slot = 0, state = 0, item = 0, charged = 0, released = 0; float x = 0, y = 0, z = 0; };
struct Aims { int heard = 0; std::vector<Aim> list; };
std::map<std::string, Aims> g_aims;
struct Circle { uint32_t slot = 0; float at[3] = {}; bool wanted = false; };
Circle g_circles[8];
bool g_aimed = false, g_ghost = false, g_searching = false;
constexpr int kFriendCircle = 16;

uint32_t Phantom(int i) { return Scratch() + 0x10000 + uint32_t(i) * 0x2000; }
bool IsPhantom(uint32_t o) { return o >= Phantom(0) && o < Phantom(4); }
void Copy(uint32_t to, uint32_t from, uint32_t size) { for (uint32_t i = 0; i < size; i += 4) Mem::Write32(to + i, Mem::Read32(from + i)); }
// A stand-in for a friend's character, good enough for the game to compare spells.
void MakePhantom(int i, const Aim& a, int age) {
    const uint32_t o = Phantom(i), me = Player(0);
    Copy(o, me, kPlayerSize); Copy(o + 0x1000, Mem::Read32(me + kWorkOf), kWorkSize);
    Mem::Write32(o + kWorkOf, o + 0x1000);
    Mem::Write32(o + kStateNow, uint32_t(a.state)); Mem::Write32(o + kSub, 1); Mem::Write32(o + kSpell, uint32_t(a.item));
    Mem::Write32(o + kReleased, a.released ? uint32_t(a.released + age) : 0); Mem::Write32(o + kAiming, uint32_t(a.charged));
    for (const uint32_t at : {kAimAt, kAt}) { PutF(o + at, a.x); PutF(o + at + 4, a.y); PutF(o + at + 8, a.z); }
    Mem::Write32(o + kSword, 0xFFFFFFFFu); Mem::Write32(o + kLinks, 0);
}

void AimFrame(CpuContext* ctx) {
    Json rows = Json::List();
    bool any = false;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        if (!p || (p == Moogle() && ChaliceFollows())) continue;
        const int state = int32_t(Mem::Read32(p + kStateNow));
        if ((state != 2 && state != 6) || Mem::Read32(p + kSub) != 1) continue;
        rows.Add(Row({int64_t(i), state, int64_t(Mem::Read32(p + kSpell)), int64_t(Mem::Read32(p + kAiming)), int64_t(Mem::Read32(p + kReleased)),
                      Hundred(GetF(p + kAimAt)), Hundred(GetF(p + kAimAt + 4)), Hundred(GetF(p + kAimAt + 8))}));
        any = true;
    }
    if ((any && g_now % 2 == 0) || any != g_aimed) { g_out.Set("s", std::move(rows)); g_any = true; }
    g_aimed = any;

    for (Circle& c : g_circles) c.wanted = false;
    int n = 0;
    for (auto it = g_aims.begin(); it != g_aims.end();) {
        if (g_now - it->second.heard > 40) { it = g_aims.erase(it); continue; }
        for (const Aim& a : it->second.list) if (a.charged && n < 8) { Circle& c = g_circles[n++]; c.wanted = true; c.at[0] = a.x; c.at[1] = a.y; c.at[2] = a.z; }
        ++it;
    }
    for (int i = 0; i < 8; ++i) {
        Circle& c = g_circles[i];
        if (!c.wanted && c.slot) Call(ctx, 0x8006A148, {kFlat, std::exchange(c.slot, 0), 0});
        if (!c.wanted || c.slot) continue;
        c.slot = Call(ctx, 0x8006A178, {kFlat});
        if (int32_t(c.slot) <= 0) { c.slot = 0; continue; }
        Call(ctx, 0x8006A350, {kFlat, uint32_t(0x47 + 1 + i % 3) | 0x100, c.slot});
        ctx->fpr[1].d = 0;
        Call(ctx, 0x8006A2FC, {kFlat, Place(c.at[0], c.at[1], c.at[2])});
        Call(ctx, 0x8006A1B0, {kFlat, uint32_t(kFriendCircle + i), 0});
        Call(ctx, 0x8006A500, {kFlat});
    }
}

// A friend's spell: seen here, and felt by our own players. Monsters are hit on the friend's PC only.
void Cast(CpuContext* ctx, const std::vector<Json>& v) {
    const uint32_t p = Player(0);
    const int item = v.size() < 4 ? 0 : int(v[0].Int());
    if (!p || item < 0x1F5 || item > 0x4FF || !Valid(Mem::Read32(kChalice))) return;
    Note("a friend casts " + std::to_string(item));
    g_ghost = true;
    for (const uint32_t step : {2u, 3u}) Call(ctx, 0x8010CBC8, {p, uint32_t(item), step, 0, Place(Part(v[1]), Part(v[2]), Part(v[3]))});
    g_ghost = false;
}

// Two PCs' players cast together. Whoever notices first tells the other what it has become.
void Combined(CpuContext* ctx, const std::string& from, const std::vector<Json>& v) {
    if (v.size() < 9 || v[0].Text() != g_me) return;
    const uint32_t p = Player(uint32_t(std::clamp<int64_t>(v[1].Int(), 0, 3)));
    if (!p) return;
    const int state = int32_t(Mem::Read32(p + kStateNow)), sub = int32_t(Mem::Read32(p + kSub));
    const bool both = sub == 2 && int32_t(Mem::Read32(p + kSubFrame)) < 10 && Mem::Read32(p + kLinks) != 0 && from < g_me;     // noticed here as well
    if ((state != 2 && state != 6) || (sub != 1 && !both)) return;
    const int item = int(std::clamp<int64_t>(v[2].Int(), 0, 0x4FF));
    Aim a; a.slot = 0; a.state = state; a.item = item; a.x = Part(v[3]); a.y = Part(v[4]); a.z = Part(v[5]);
    MakePhantom(0, a, 0);
    Mem::Write32(p + kSpell, uint32_t(item));
    PutF(p + kAimAt, a.x); PutF(p + kAimAt + 4, a.y); PutF(p + kAimAt + 8, a.z);
    Mem::Write32(p + kAiming, 0); Mem::Write32(p + kReleased, 0);
    Mem::Write32(p + kTogether, uint32_t(v[6].Int())); Mem::Write32(p + kSwordMode, uint32_t(v[7].Int()));
    if (state == 6) Mem::Write32(p + kSword, uint32_t(v[8].Int()));
    Mem::Write32(p + kLinks, 1); Mem::Write32(p + kLink, Phantom(0));
    if (!both) { Call(ctx, 0x80127800, {p}); Call(ctx, 0x8011F9A8, {p}); }        // addSubStat, putComboParticle
    RT_LOG(RT_TAG_OS) << "online: cast together with a friend, spell " << item << std::endl;
}

void Search(CpuContext* ctx) {
    if (!g_shared || g_searching || g_aims.empty() || !Player(0)) { func_8010B9B8(ctx); return; }
    uint32_t saved[4];
    struct Guest { std::string id; int slot = 0; uint32_t at = 0; } guests[4];
    int n = 0;
    for (uint32_t i = 0; i < 4; ++i) saved[i] = Mem::Read32(kParty + i * 4);
    uint32_t place = 0;
    for (const auto& [id, aims] : g_aims) for (const Aim& a : aims.list) {
        while (place < 4 && Valid(saved[place])) ++place;
        if (place >= 4) break;
        MakePhantom(int(place), a, g_now - aims.heard + 3);      // and about three frames on the way
        guests[n++] = {id, a.slot, Phantom(int(place))};
        Mem::Write32(kParty + place++ * 4, guests[n - 1].at);
    }
    g_searching = true;
    func_8010B9B8(ctx);
    g_searching = false;
    for (uint32_t i = 0; i < 4; ++i) Mem::Write32(kParty + i * 4, saved[i]);
    for (int i = 0; i < n; ++i) {
        const uint32_t o = guests[i].at;
        if (Mem::Read32(o + kSub) != 2 || Mem::Read32(o + kLinks) == 0) continue;
        Json row = Json::List();
        row.Add(guests[i].id);
        for (const int64_t v : {int64_t(guests[i].slot), int64_t(Mem::Read32(o + kSpell)), Hundred(GetF(o + kAimAt)), Hundred(GetF(o + kAimAt + 4)), Hundred(GetF(o + kAimAt + 8)),
                                int64_t(Mem::Read32(o + kTogether)), int64_t(int32_t(Mem::Read32(o + kSwordMode))), int64_t(int32_t(Mem::Read32(o + kSword)))}) row.Add(v);
        Say("y", std::move(row));
        g_aims.erase(guests[i].id);
        RT_LOG(RT_TAG_OS) << "online: spells combine: " << Mem::Read32(o + kTogether) << std::endl;
    }
}

} // namespace ShareCode

void ShareState(uint32_t object, int state) {
    using namespace ShareCode;
    if (g_replaying || !IsItem(object)) return;
    if (state == 0xE) if (const auto it = g_loot.find(object); it != g_loot.end()) {
        const std::string key = it->second.key;
        const Loot loot = it->second;
        g_loot.erase(it);
        if (!g_shared) return;
        g_gone[key] = g_now;
        Say("t", key);
        const int who = PlayerNumber(Mem::Read32(object + kOwner));
        if (g_host == g_me) Wants(key, g_me);
        else if (who >= 0) g_grabs[key] = {loot.mode, loot.item, g_now, uint32_t(who)};
    }
    if (!g_shared) return;
    if (state == 0x1F && IsHeavy(Kind(object))) Say("b", "p" + std::to_string(HeavyKey(object)));
}

void ShareKeyOf(CpuContext* ctx, uint32_t monster) { ShareCode::Script(ctx, monster, "send_intMonster_Logic", {99999, 0}); }

uint32_t ScriptGlobal(int n) { return ShareCode::Global(n); }
uint32_t ScriptVar(uint32_t object, int n) { return ShareCode::Var(object, n); }
int ScriptClass(const char* className) { return ShareCode::ClassNumber(className); }
void ScriptCall(CpuContext* ctx, uint32_t object, const char* name, std::initializer_list<uint32_t> args) { ShareCode::Script(ctx, object, std::string(name), args); }
uint32_t ScriptObject(const char* className, int number) {
    using namespace ShareCode;
    const int wanted = ClassNumber(className);
    uint32_t found = 0;
    if (wanted >= 0) EveryObject([&](uint32_t o) { if (int16_t(Mem::Read16(o + kClass)) == wanted && int(Mem::Read32(Var(o, 0))) == number) found = o; });
    return found;
}

float ShareFade() { using namespace ShareCode; return std::clamp(float(g_now - g_left) / 45.0f, 0.0f, 1.0f) * (g_left > 0 ? 1.0f : 0.0f); }

void ShareHear(CpuContext* ctx, const Told& told, const Scene& around) {
    using namespace ShareCode;
    const Json& m = *told.what;
    g_me = around.me; g_host = around.host;
    for (const Json& row : m["h"].Items()) HearHeavy(ctx, told.from, row.Items());
    for (const Json& row : m["n"].Items()) NewItem(ctx, row.Items());
    if (told.from == around.host && !m["c"].Items().empty()) HearContents(ctx, m["c"]);
    for (const Json& key : m["b"].Items()) {
        const std::string name = key.Text();
        Note("told of " + name + " by " + told.from);
        if (name.rfind("c", 0) == 0) { if (const uint32_t o = Chest(name)) Open(ctx, o); }
        if (name.rfind("p", 0) != 0) continue;
        const auto it = g_heavy.find(std::atoi(name.c_str() + 1));
        if (it == g_heavy.end() || !it->second.object) continue;
        Unmark(it->second);
        Replay r;
        Call(ctx, 0x80127838, {it->second.object, 0x1F, 0, 0});
    }
    for (const Json& key : m["t"].Items()) { Note("taken " + key.Text()); if (g_host == g_me) Wants(key.Text(), told.from); Taken(ctx, key.Text()); }
    if (told.from == around.host) {
        for (const Json& row : m["T"].Items()) HearAward(row.Items(), around);
        if (m["l"].IsObject()) HearLoot(ctx, m["l"]["i"]);
    }
    HearLocks(ctx, m["g"].Items());
    if (m["sx"].True()) g_aims.erase(told.from);
    if (!m["s"].Items().empty()) {
        Aims& aims = g_aims[told.from];
        aims.heard = g_now; aims.list.clear();
        for (const Json& row : m["s"].Items()) {
            const std::vector<Json>& v = row.Items();
            if (v.size() < 8 || aims.list.size() >= 4) continue;
            Aim a;
            a.slot = int(std::clamp<int64_t>(v[0].Int(), 0, 3)); a.state = v[1].Int() == 6 ? 6 : 2; a.item = int(std::clamp<int64_t>(v[2].Int(), 0, 0x4FF));
            a.charged = v[3].Int() != 0; a.released = int(std::clamp<int64_t>(v[4].Int(), 0, 500));
            a.x = Part(v[5]); a.y = Part(v[6]); a.z = Part(v[7]);
            aims.list.push_back(a);
        }
    }
    for (const Json& row : m["y"].Items()) Combined(ctx, told.from, row.Items());
    for (const Json& row : m["z"].Items()) Cast(ctx, row.Items());
    if (const std::vector<Json>& j = m["j"].Items(); !j.empty()) Leave(int(j[0].Int(-1)), told.from);
    if (const std::vector<Json>& q = m["q"].Items(); !q.empty() && told.from == g_leader) { g_answered = true; g_answer = int(q[0].Int()); }
}

void ShareFrame(CpuContext* ctx, const Scene& around, const std::string& area) {
    using namespace ShareCode;
    ++g_now;
    g_me = around.me; g_host = around.host; g_where = area;
    if (!g_shared) { g_shared = true; g_entered = g_now; }
    if (!g_leader.empty() && !g_answered && std::none_of(around.others.begin(), around.others.end(), [](const Traveller& t) { return t.id == g_leader; })) { g_leader.clear(); g_left = -1000; }
    HeavyFrame(ctx, around);
    LootFrame(around);
    const bool aimed = g_aimed;
    AimFrame(ctx);
    if (aimed && !g_aimed) g_out.Set("sx", true);

    // Contents and locks: when somebody arrives and whenever they change.
    static size_t before = 0;
    static int saidAt = 0;
    size_t now = 0;
    const auto mix = [&](size_t v) { now = now * 1000003 + v; };
    for (const Traveller& t : around.others) if (t.caravan == around.caravan) mix(std::hash<std::string>()(t.id));
    Json contents = g_now % 10 == 0 ? Contents() : Json();
    if (g_now % 10 == 0) {
        Json locks = Json::List();
        for (int i = 0; i < 8; ++i) { const uint32_t v = Mem::Read32(Global(43 + i)); locks.Add(int64_t(v)); mix(v); }
        if (g_host == g_me) mix(std::hash<std::string>()(contents.Dump()));
        if (now != before || g_now - saidAt > 500 || g_now < saidAt) {
            before = now; saidAt = g_now;
            if (g_host == g_me) g_out.Set("c", std::move(contents));
            g_out.Set("g", std::move(locks));
            g_any = true;
        }
    }
    if (!g_toldExit && Exit(-1)) { g_toldExit = true; g_out.Set("j", Row({int64_t(Mem::Read32(Var(Exit(-1), 0)))})); g_any = true; }

    static const bool log = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr;
    if (log && g_now % 12 == 0) for (const auto& [key, h] : g_heavy) if (h.object)
        RT_LOG(RT_TAG_OS) << "thing " << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() << " " << key
                          << " " << (h.keeper.empty() ? "-" : h.keeper) << " " << h.claim << " " << GetF(h.object + kAt) << " " << GetF(h.object + kAt + 8)
                          << " by " << PlayerNumber(CarrierOf(h.object)) << " told " << (h.known ? h.carrier : -1) << std::endl;
    if (!g_any) return;
    g_out.Set("a", area);
    Tell(g_out);
    g_out = Json(); g_any = false;
}

// For tests, what a robot at the pad needs to know: <orders>.see twelve times a second, <orders>.grid when it asks for the ground.
namespace ShareCode {
void WriteWhole(const std::string& file, const std::string& text) {
    { std::ofstream out(file + ".tmp", std::ios::binary); out << text; }
    std::error_code ec;
    std::filesystem::rename(file + ".tmp", file, ec);
}
bool Bump(CpuContext* ctx, const float* at, float dx, float dy, float dz, float radius, uint32_t mask) {
    const uint32_t v = Scratch() + 0x5700, values[] = {v, v + 16};
    PutF(v, at[0]); PutF(v + 4, at[1]); PutF(v + 8, at[2]); PutF(v + 16, dx); PutF(v + 20, dy); PutF(v + 24, dz);
    ctx->fpr[1].d = double(radius);
    return Call(ctx, 0x800B8FE0, {0x802685E0u, values[0], values[1], mask}) != 0;      // CMapPcs::CheckHitCylinderNear
}
// The ground our first player could walk to from here: squares of 8, each with its height and the ways out of it.
void Ground(CpuContext* ctx, const std::string& file) {
    constexpr float kSide = 8;
    const uint32_t p = Player(0), mask = Mem::Read32(p + 0x1C4), hit = Scratch() + 0x5740;
    const float half = GetF(p + 0x134);
    struct Cell { int x, z, level; bool operator<(const Cell& o) const { return std::tie(x, z, level) < std::tie(o.x, o.z, o.level); } };
    std::map<Cell, std::pair<float, int>> cells;
    std::vector<Cell> open;
    const auto add = [&](int x, int z, float y) {
        Cell c{x, z, int(std::floor(y / 12))};
        for (const int d : {0, 1, -1}) if (const auto it = cells.find({x, z, c.level + d}); it != cells.end() && std::fabs(it->second.first - y) < 8) return;
        cells[c] = {y, 0}; open.push_back(c);
    };
    add(int(std::lround(GetF(p + kAt) / kSide)), int(std::lround(GetF(p + kAt + 8) / kSide)), GetF(p + kAt + 4));
    for (size_t n = 0; n < open.size() && n < 40000; ++n) {
        const Cell c = open[n];
        for (int way = 0; way < 8; ++way) {
            const int dx = (way == 0 || way == 4 || way == 5) - (way == 1 || way == 6 || way == 7), dz = (way == 2 || way == 4 || way == 6) - (way == 3 || way == 5 || way == 7);
            float at[3] = {};
            bool free = false;
            // A narrow bridge can lie beside the middle of the squares: try a little to either side as well.
            for (const float side : {0.f, 3.f, -3.f}) {
              if (free) break;
              at[0] = c.x * kSide; at[1] = cells[c].first + 5 + half; at[2] = c.z * kSide;
              if (side != 0 && Bump(ctx, at, -dz * side, 0, dx * side, 1, mask)) continue;     // not through a fence
              free = true;
              at[0] = c.x * kSide - dz * side; at[1] = cells[c].first + 5 + half; at[2] = c.z * kSide + dx * side;
              for (int step = 0; step < 2 && free; ++step) {
                if (Bump(ctx, at, dx * kSide / 2, 0, dz * kSide / 2, half, mask)) { free = false; break; }
                at[0] += dx * kSide / 2; at[2] += dz * kSide / 2;
                if (!Bump(ctx, at, 0, -20, 0, half, mask)) { free = false; break; }
                Call(ctx, 0x800B8FB0, {0x802685E0u, hit});
                at[1] = GetF(hit + 4) + 5;
              }
            }
            if (!free) continue;
            cells[c].second |= 1 << way;
            add(c.x + dx, c.z + dz, at[1] - 5 - half);
        }
    }
    std::ostringstream out;
    for (const auto& [c, v] : cells) out << c.x << ' ' << c.z << ' ' << v.first << ' ' << v.second << '\n';
    WriteWhole(file + ".grid", out.str());
    RT_LOG(RT_TAG_OS) << "test:   ground " << cells.size() << " squares" << std::endl;
}
void See(const std::string& file) {
    std::ostringstream out;
    const uint32_t p = Player(0);
    const auto place = [&](uint32_t o) -> std::ostream& { return out << ' ' << GetF(o + kAt) << ' ' << GetF(o + kAt + 4) << ' ' << GetF(o + kAt + 8); };
    const uint32_t carries = Mem::Read32(p + kCarries);
    out << "frame " << g_now << ' ' << g_where << "\nme"; place(p) << ' ' << GetF(p + kTurnAt) << ' ' << Mem::Read16(Mem::Read32(p + kWorkOf) + 0x1C) << ' ' << Mem::Read32(p + kStateNow)
        << ' ' << (Valid(carries) ? Kind(carries) * 1000 + Number(carries) : 0) << ' ' << GetF(0x802688A0u) << ' ' << Mem::Read32(kFlat + 0x12A0) << ' ' << Mem::Read16(Mem::Read32(p + kWorkOf) + 0x1A) << '\n';
    if (const uint32_t c = Mem::Read32(kChalice); Valid(c)) { out << "chalice"; place(c) << '\n'; }
    for (uint32_t i = 0; i < 64; ++i) if (const uint32_t o = Mem::Read32(kMonsters + i * 4); Valid(o) && Alive(o)) {
        out << "monster " << i; place(o) << ' ' << Mem::Read16(Mem::Read32(o + kWorkOf) + 0x1C) << ' ' << Mem::Read32(o + kStateNow);
        for (uint32_t k = 0; k < 4; ++k) out << ' ' << Mem::Read16(o + kDrops + k * 2);
        out << " key " << (Mem::Read32(Var(o, 19)) >> 28) << ((Mem::Read32(Var(o, 2)) & 32) ? " holds" : "") << '\n';
    }
    EveryObject([&](uint32_t o) {
        if (IsItem(o)) { out << "item " << Kind(o) << ' ' << Number(o); place(o) << ' ' << Mem::Read32(Var(o, 5)) << ' ' << Mem::Read32(o + kStateNow) << '\n'; }
        else if (IsThing(o) && Kind(o) == kLockKind) { const uint32_t n = Mem::Read32(Var(o, 1)); out << "lock " << n; place(o) << ' ' << Mem::Read32(Global(43 + int(n & 7))) << '\n'; }
        else if (IsThing(o) && Kind(o) == kChestKind) { out << "chest " << Number(o); place(o) << ' ' << Mem::Read32(Var(o, 5)) << '\n'; }
    });
    out << "end\n";
    WriteWhole(file + ".see", out.str());
}
} // namespace ShareCode

void ShareTest(CpuContext* ctx) {
    using namespace ShareCode;
    static const char* const file = std::getenv("WIICOMPILED_ONLINE_DO");
    if (!file || !Player(0)) return;
    if (g_now % 2 == 0) See(file);
    std::ifstream in(file);
    std::string what;
    if (!in) return;
    const uint32_t p = Player(0);
    const auto bring = [&](float x, float y, float z) {
        if (Heavy* h = ChaliceNow(); h && !Mine(*h)) { Unmark(*h); Claim(kChaliceKind * 1000, *h); }
        for (const uint32_t o : {Moogle(), Mem::Read32(kChalice)}) if (Valid(o)) PutAt(o, x + 6, y + 1, z - 6);
    };
    while (in >> what) {
        float x = 0, y = 0, z = 0;
        int n = 0;
        if (what == "go" && in >> x >> y >> z) { bring(x, y, z); PutAt(p, x, y, z); }
        if (what == "step" && in >> x >> y >> z) PutAt(p, x, y, z);            // alone, without the chalice
        if (what == "set") { std::string name; int number = 0; in >> name >> number >> n; const int c = ClassNumber(name.c_str()); EveryObject([&](uint32_t o) { if (int16_t(Mem::Read16(o + kClass)) == c) RT_LOG(RT_TAG_OS) << "test:   " << name << " class " << c << " number " << int32_t(Mem::Read32(Var(o, 0))) << " is " << int32_t(Mem::Read32(Var(o, 5))) << std::endl; if (int16_t(Mem::Read16(o + kClass)) == c && (number < 0 || int(Mem::Read32(Var(o, name == "SwitchSphere" ? 20 : 0))) == number)) Mem::Write32(Var(o, 5), uint32_t(n)); }); }     // a switch, as if hit
        if (what == "var") { std::string name; int index = 0; in >> name >> index >> n; const int c = ClassNumber(name.c_str()); EveryObject([&](uint32_t o) { if (int16_t(Mem::Read16(o + kClass)) == c) { RT_LOG(RT_TAG_OS) << "test:   " << name << " " << int32_t(Mem::Read32(Var(o, 0))) << " " << index << " was " << int32_t(Mem::Read32(Var(o, index))) << " at " << GetF(o + kAt) << " " << GetF(o + kAt + 8) << std::endl; if (n >= 0) Mem::Write32(Var(o, index), uint32_t(n)); } }); }
        if (what == "global") { int index = 0; in >> index >> n; RT_LOG(RT_TAG_OS) << "test:   global " << index << " was " << int32_t(Mem::Read32(Global(index))) << std::endl; if (n >= 0) Mem::Write32(Global(index), uint32_t(n)); }
        if (what == "asked") { RT_LOG(RT_TAG_OS) << "test:   questions" << [] { std::string s; for (int i = 149; i < 176; ++i) s += " " + std::to_string(Mem::Read16(kGameAt + 8 + 0x11CC + uint32_t(i) * 2)); return s; }() << std::endl; }
        if (what == "call") { std::string name, script; in >> name >> script >> n; const int c = ClassNumber(name.c_str()); std::vector<uint32_t> all; EveryObject([&](uint32_t o) { if (int16_t(Mem::Read16(o + kClass)) == c) all.push_back(o); }); for (const uint32_t o : all) Script(ctx, o, script + name, {uint32_t(n)}); }
        if (what == "work") { int index = 0; in >> index >> n; Mem::Write16(kGameAt + 8 + 0x11CC + uint32_t(index & 255) * 2, uint16_t(n)); }       // the story's own numbers
        if (what == "to" && in >> n) EveryObject([&](uint32_t o) {        // 12000: key 0; 26000: lock 0
            if (IsThing(o) && Kind(o) * 1000 + (Kind(o) == kLockKind ? int(Mem::Read32(Var(o, 1))) : Number(o)) == n) { bring(GetF(o + kAt) + 7, GetF(o + kAt + 4) + 1, GetF(o + kAt + 8) - 9); PutAt(p, GetF(o + kAt) + 7, GetF(o + kAt + 4) + 1, GetF(o + kAt + 8)); PutF(p + kTurnGoal, -1.57f); PutF(p + kTurnAt, -1.57f); }
        });
        if (what == "near") EveryObject([&](uint32_t o) { if (IsThing(o) && !IsItem(o) && std::hypot(GetF(o + kAt) - GetF(p + kAt), GetF(o + kAt + 8) - GetF(p + kAt + 8)) < 400)
            RT_LOG(RT_TAG_OS) << "test:   near " << ClassName(int16_t(Mem::Read16(o + kClass))) << " " << GetF(o + kAt) << " " << GetF(o + kAt + 4) << " " << GetF(o + kAt + 8) << " turn " << GetF(o + kTurnAt) << std::endl; });
        if (what == "shown" && in >> n) Mem::Write32(kFlat + 0x12A0, uint32_t(n));       // 2 a scene, 31 play
        if (what == "window" && in >> n) Call(ctx, 0x8009B5FC, {Mem::Read32(0x802EA1C0u + 0x10C + 9 * 4), Mem::Read32(kGameAt + 0xE1E0 + uint32_t(n) * 4), 320, 224, 168, 15, 0xFFFFFFFFu, 0xFFFFFFFFu});
        if (what == "dead") {                   // which monsters are remembered as dead, and which stand
            std::ostringstream line;
            for (uint32_t i = 0; i < 9; ++i) line << std::hex << Mem::Read32(0x80299F60u + 0x12F0 + i * 8) << ':' << Mem::Read32(0x80299F60u + 0x12F4 + i * 8) << ' ';
            line << std::dec << "part " << int16_t(Mem::Read16(kGameAt + 8 + 0x13CE)) << " alive";
            for (uint32_t i = 0; i < 64; ++i) if (const uint32_t o = Mem::Read32(kMonsters + i * 4); Valid(o) && Alive(o) && Mem::Read16(Mem::Read32(o + kWorkOf) + 0x1C)) line << ' ' << i << '=' << Mem::Read16(Mem::Read32(o + kWorkOf) + 0x1C) << '/' << Mem::Read16(Mem::Read32(o + kWorkOf) + 0x1A);
            RT_LOG(RT_TAG_OS) << "test:   dead " << line.str() << std::endl;
        }
        if (what == "revive") Call(ctx, 0x80069D20, {kFlat, 0xFFFFFFFFu});              // CFlatRuntime2::resetSpawnBit: as the scripts do after a level
        if (what == "exit" && in >> n) { if (n >= 0) Leave(n, ""); else EveryObject([&](uint32_t o) { if (int16_t(Mem::Read16(o + kClass)) == ClassNumber("MapJump")) RT_LOG(RT_TAG_OS) << "test:   exit " << int32_t(Mem::Read32(Var(o, 0))) << " at " << GetF(o + kAt) << " " << GetF(o + kAt + 8) << std::endl; }); }
        if (what == "by") {                     // by <class> <gap>: in front of somebody, looking at them
            std::string name; in >> name >> x;
            bool done = false;
            EveryObject([&](uint32_t o) {
                if (done || !IsThing(o) || ClassName(int16_t(Mem::Read16(o + kClass))) != name) return;
                const float t = GetF(o + kTurnAt);
                PutAt(p, GetF(o + kAt) + std::sin(t) * x, GetF(o + kAt + 4) + 1, GetF(o + kAt + 8) + std::cos(t) * x);
                PutF(p + kTurnGoal, t + 3.14159f); PutF(p + kTurnAt, t + 3.14159f); done = true;
            });
        }
        if (what == "loot") for (const auto& [o, l] : g_loot) if (Lies(o, l)) RT_LOG(RT_TAG_OS) << "test:   loot " << l.key << " " << l.mode << "/" << l.item << " at " << GetF(o + kAt) << " " << GetF(o + kAt + 8) << std::endl;
        if (what == "grab" || what == "grab2") {                   // the first piece of loot, by its name; as the B button would (2: player 2)
            const uint32_t p = Player(what == "grab2" ? 1 : 0);
            if (!p) continue;
            const Loot* first = nullptr; uint32_t at = 0;
            for (const auto& [o, l] : g_loot) if (Lies(o, l) && (!first || l.key < first->key)) { first = &l; at = o; }
            if (first) {
                const uint32_t work = Mem::Read32(p + kWorkOf), slot = Scratch() + 0x5600;
                const int mode = first->mode, item = first->item;
                RT_LOG(RT_TAG_OS) << "test:   grabs " << first->key << std::endl;
                Mem::Write32(at + kOwner, p);
                Call(ctx, 0x80127838, {at, 0xE, 0, 0});
                if (mode == 2) Call(ctx, 0x800A1B5C, {work, uint32_t(item)}); else Call(ctx, item >= 0x9F && item <= 0xFF ? 0x800A1BE8 : 0x800A1F08, {work, uint32_t(item), slot});
            }
        }
        if (what == "fill" && in >> n && n >= 0 && n < 64) if (const uint32_t o = Mem::Read32(kMonsters + uint32_t(n) * 4); Valid(o) && Alive(o)) {       // 50 gil and two items
            for (uint32_t i = 0; i < 4; ++i) Mem::Write16(o + kDrops + i * 2, uint16_t(i == 0 ? 0x4032 : i < 3 ? 380 + i : 0));
        }
        if (what == "found" && in >> n) for (uint32_t i = 0; i < 4; ++i) if (const uint32_t at = Mem::Read32(Player(0) + kWorkOf) + 0x1F6 + i * 2; int16_t(Mem::Read16(at)) <= 0) { Mem::Write16(at, uint16_t(n)); break; }       // an artifact, in hand
        if (what == "score" && in >> n) for (uint32_t i = 0; i < 4; ++i, n -= 10) if (Player(i)) Mem::Write16(Mem::Read32(Player(i) + kWorkOf) + 0xBC4, uint16_t(std::max(n, 0)));
        if (what == "stones" || what == "joined") for (uint32_t i = 0; i < 4; ++i) if (Player(i)) {     // two of Fire: one in the command list, or both joined there
            const uint32_t work = Mem::Read32(Player(i) + kWorkOf);
            int bag[2] = {-1, -1};
            for (int k = 0, slot = 63; slot >= 0 && k < 2; --slot) if (int16_t(Mem::Read16(work + 0xB6 + uint32_t(slot) * 2)) <= 0) bag[k++] = slot;
            for (const int slot : bag) if (slot >= 0) { Mem::Write16(work + 0xB6 + uint32_t(slot) * 2, 0xDF); Mem::Write16(work + 0xB4, uint16_t(Mem::Read16(work + 0xB4) + 1)); }
            Mem::Write16(work + 0x204 + 4, uint16_t(bag[0]));
            if (what == "stones") continue;
            Mem::Write16(work + 0x204 + 6, uint16_t(bag[1]));
            Mem::Write16(work + 0x214 + 4, 0x208); Mem::Write16(work + 0x214 + 6, 0xFFFF);
        }
        if (what == "list") for (uint32_t i = 0; i < 4; ++i) if (Player(i)) {
            const uint32_t work = Mem::Read32(Player(i) + kWorkOf);
            std::string s;
            for (uint32_t k = 0; k < Mem::Read16(work + 0xBAA) && k < 8; ++k) s += " " + std::to_string(int16_t(Mem::Read16(work + 0x204 + k * 2))) + "/" + std::to_string(int16_t(Mem::Read16(work + 0x214 + k * 2)));
            RT_LOG(RT_TAG_OS) << "test:   player " << i << " list" << s << " third is " << Call(ctx, 0x8009F458, {work, 2}) << std::endl;
        }
        if (what == "prizes") Call(ctx, 0x80096800, {0x802EA1C0u, 2});                    // straight to the choice at the end
        if (what == "treasure" && in >> n && n >= 0 && n < 64) if (const uint32_t o = Mem::Read32(kMonsters + uint32_t(n) * 4); Valid(o) && Alive(o)) for (uint32_t i = 0; i < 4; ++i) Mem::Write16(o + kDrops + i * 2, uint16_t(i ? 0 : 0xA0));       // an artifact
        if (what == "flag" && in >> n) { const uint32_t at = kGameAt + 8 + 0x10CC + uint32_t(n); Mem::Write8(at, Mem::Read8(at) ^ 1); }     // one byte of the story
        if (what == "shop" && in >> n >> x && n >= 0 && n < 4) if (const uint32_t work = Mem::Read32(0x8021EEC0u + 0xC5C0u + uint32_t(n) * 4); Valid(work)) {       // player n: 4 a shop, 5 the smith
            Call(ctx, 0x800A0628, {work, 3, 100, 0, 0, 0, 0, 0}); Call(ctx, 0x800A0628, {work, 0, 0, 0, 0, 0, 0, 0});
            for (const uint32_t item : {390u, 391u, 380u}) Call(ctx, 0x800A0628, {work, 1, item, 0, 0, 0, 0, 0});
            Call(ctx, 0x800A0628, {work, 2, 33560579, 1572876, 0, 0, 0, 0}); Call(ctx, 0x800A0628, {work, uint32_t(x), 0, 0, 0, 0, 0, 0});
        }
        if (what == "save") Call(ctx, 0x800C369C, {0x802F2628u});                                // as at a save point, without the card
        if (what == "goal" && in >> n >> x && n >= 0 && n < 4) if (const uint32_t work = Mem::Read32(0x8021EEC0u + 0xC5C0u + uint32_t(n) * 4); Valid(work)) Mem::Write8(work + 0xBA4, uint8_t(x));
        if (what == "ground") Ground(ctx, file);
        if (what == "map" && in >> n) { MapTest(n); }
        if (what == "face" && in >> x) { PutF(p + kTurnGoal, x); PutF(p + kTurnAt, x); }
        if (what == "kill" && in >> n && n >= 0 && n < 64) if (const uint32_t o = Mem::Read32(kMonsters + uint32_t(n) * 4); Valid(o) && Alive(o))
            Call(ctx, 0x8010F5BC, {o, uint32_t(-int(Mem::Read16(Mem::Read32(o + kWorkOf) + 0x1C))), p});
        if (what == "hurt" && in >> n >> x && n >= 0 && n < 64) if (const uint32_t o = Mem::Read32(kMonsters + uint32_t(n) * 4); Valid(o) && Alive(o)) Call(ctx, 0x8010F5BC, {o, uint32_t(-int(x)), p});
        if (what == "hp" && in >> n) Call(ctx, 0x8010F5BC, {p, uint32_t(n), 0});
        if (what == "lift") Call(ctx, kPlayerCarry, {p, 0, Mem::Read32(kChalice), 1});
        if (what == "spells") for (uint32_t i = 0x1F5, t = Mem::Read32(kGameAt + kItemTable); i < 0x240; ++i)
            RT_LOG(RT_TAG_OS) << "spell " << i << " kind " << Mem::Read16(t + i * kRow + 2) << " sta " << Mem::Read16(t + i * kRow + 8) << " status " << Mem::Read16(t + i * kRow + 10) << " bank " << Mem::Read16(t + i * kRow + 0x12) << " scale " << Mem::Read16(t + i * kRow + 0x10) << std::endl;
        if (what == "names") for (uint32_t i = 0, f = Mem::Read32(kFlat + 0x20); i < Mem::Read32(kFlat + 0x1C); ++i, f += 0x50) {
            std::string name;
            for (uint32_t k = 0; k < 28; ++k) if (const char c = char(Mem::Read8(f + 4 + k)); c) name += c; else break;
            if (Mem::Read32(f + 0x40) != 0) RT_LOG(RT_TAG_OS) << "name " << name << " " << Mem::Read32(f + 0x40) << " " << Mem::Read32(f + 0x44) << " args " << Mem::Read32(f + 0x24) << std::endl;
        }
        if (what == "cast" && in >> n) { Mem::Write32(p + kSpell, uint32_t(n)); Call(ctx, 0x80127838, {p, 2, 0, 0}); }
        RT_LOG(RT_TAG_OS) << "test: " << what << " at " << GetF(p + kAt) << " " << GetF(p + kAt + 4) << " " << GetF(p + kAt + 8) << std::endl;
    }
    const auto show = [&](const char* name, uint32_t o) { RT_LOG(RT_TAG_OS) << "test:   " << name << " " << Kind(o) << "/" << Number(o) << " at " << GetF(o + kAt) << " " << GetF(o + kAt + 4) << " " << GetF(o + kAt + 8) << (Kind(o) == kChestKind && Mem::Read32(Var(o, 5)) == 32 ? " open" : "") << (IsItem(o) ? " m5 " + std::to_string(Mem::Read32(Var(o, 5))) + (Broken(o) ? " broken" : "") : "") << std::endl; };
    EveryObject([&](uint32_t o) { if (IsItem(o) && (Kind(o) != kChaliceKind)) show("item", o); if (IsThing(o) && (Kind(o) == kChestKind || Kind(o) == kLockKind) && std::hypot(GetF(o + kAt) - GetF(p + kAt), GetF(o + kAt + 8) - GetF(p + kAt + 8)) < 70) show(Kind(o) == kLockKind ? "lock" : "chest", o); });
    RT_LOG(RT_TAG_OS) << "test:   locks " << Mem::Read32(Global(43)) << " " << Mem::Read32(Global(44)) << " " << Mem::Read32(Global(45)) << " stage" << [] { std::string s; for (int i = 51; i < 59; ++i) s += " " + std::to_string(int32_t(Mem::Read32(Global(i)))); return s; }()
                      << " work40 " << Mem::Read16(kGameAt + 8 + 0x11CC + 80) << " hp " << Mem::Read16(Mem::Read32(p + kWorkOf) + 0x1C)
                      << " gil " << Mem::Read32(Mem::Read32(p + kWorkOf) + 0x200) << " items " << Mem::Read16(Mem::Read32(p + kWorkOf) + 0xB4) << " artifacts " << int16_t(Mem::Read16(Mem::Read32(p + kWorkOf) + 0x1F6)) << " " << int16_t(Mem::Read16(Mem::Read32(p + kWorkOf) + 0x1F8)) << std::endl;
    in.close();
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

void ShareAlone(CpuContext* ctx) {
    using namespace ShareCode;
    if (!g_shared) { ++g_now; LootTidy(); }         // what is picked up alone is gone for those who come later, too
    if (!g_leader.empty() && !g_answered) { g_leader.clear(); g_left = -1000; }        // left without a leader: our player answers
    if (!std::exchange(g_shared, false)) return;
    for (auto& [key, h] : g_heavy) { Unmark(h); h.keeper.clear(); h.known = false; h.claim = 0; }
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    for (Circle& c : g_circles) { if (c.slot) Call(ctx, 0x8006A148, {kFlat, c.slot, 0}); c = Circle(); }
    *ctx = *registers;
    g_aims.clear(); g_out = Json(); g_any = false;
}

void ShareGone() {
    using namespace ShareCode;
    if (g_shared && g_any) { g_out.Set("a", g_where); Tell(g_out); }
    g_shared = false;
    g_heavy.clear(); g_loot.clear(); g_takenEarly.clear(); g_winners.clear(); g_grabs.clear(); g_gone.clear(); g_missing.clear(); g_lootTo = 0; g_aims.clear();
    for (Circle& c : g_circles) c = Circle();
    for (int& u : g_unlocking) u = 0;
    g_out = Json(); g_any = g_aimed = g_toldExit = g_moogleTold = false;
    g_exitClass = -2; g_left = -1000;
    g_leader.clear(); g_answered = false;
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_itemcarry_80125650(CpuContext* ctx) {
    using namespace ShareCode;
    const uint32_t item = ctx->gpr[3];
    if (g_shared && !g_replaying && ctx->gpr[5] == 0 && IsHeavy(Kind(item)))
        if (Heavy& h = g_heavy[HeavyKey(item)]; !Mine(h)) Claim(HeavyKey(item), h);
    func_80125650(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80125650, online_itemcarry_80125650, "online_itemcarry_80125650");

// There is one moogle for the caravan: he follows whoever keeps the chalice, and ours goes where theirs is.
extern "C" void online_moogle_8011a94c(CpuContext* ctx) {
    using namespace ShareCode;
    const uint32_t moogle = ctx->gpr[3];
    if (!ChaliceFollows() || !g_moogleTold) { func_8011A94C(ctx); return; }
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    if (Mem::Read32(moogle + kStateNow) == 2) Call(ctx, 0x80127838, {moogle, 0, 0, 0});
    const float dx = g_moogle[0] - GetF(moogle + kAt), dy = g_moogle[1] - GetF(moogle + kAt + 4), dz = g_moogle[2] - GetF(moogle + kAt + 8), gap = std::hypot(dx, dz);
    if (gap > 90) PutAt(moogle, g_moogle[0], g_moogle[1], g_moogle[2]);
    else if (gap > 1) { ctx->fpr[1].d = std::min(gap * 0.22f, 5.0f); Call(ctx, kMoveVec, {moogle, Place(dx, dy, dz), 1, 1, 0, 1}); }
    else PutF(moogle + kTurnGoal, g_moogle[3]);
    *ctx = *registers;
}
REGISTER_NATIVE_FUNCTION_AS(0x8011A94C, online_moogle_8011a94c, "online_moogle_8011a94c");

extern "C" void online_putdrop_8007be74(CpuContext* ctx) {
    using namespace ShareCode;
    const uint32_t object = ctx->gpr[3];
    const std::string before = std::exchange(g_source, SourceKey(object));
    g_dropped = 0;
    Note("drops from " + g_source + (g_shared ? "" : " (alone)"));
    if (g_source[0] == 'c') Say("b", g_source);
    func_8007BE74(ctx);
    g_source = before;
}
REGISTER_NATIVE_FUNCTION_AS(0x8007BE74, online_putdrop_8007be74, "online_putdrop_8007be74");

extern "C" void online_newitem_801259e4(CpuContext* ctx) {
    using namespace ShareCode;
    const int mode = int(ctx->gpr[3]), item = int(ctx->gpr[5]);
    const bool put = (ctx->gpr[4] & 1) != 0;
    func_801259E4(ctx);
    if (g_replaying || (mode != 0 && mode != 2) || !IsItem(ctx->gpr[3])) return;
    const uint32_t object = ctx->gpr[3];
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    if (!g_source.empty()) Remember(ctx, object, g_source + ":" + std::to_string(g_dropped++), mode, item);
    else if (put && g_shared) {
        const std::string key = "p" + g_me + "-" + std::to_string(++g_putDown);
        Remember(ctx, object, key, mode, item);
        Json row = Json::List();
        row.Add(key); row.Add(mode); row.Add(item);
        for (uint32_t i = 0; i < 3; ++i) row.Add(Hundred(GetF(object + kAt + i * 4)));
        Say("n", std::move(row));
    }
    *ctx = *registers;
}
REGISTER_NATIVE_FUNCTION_AS(0x801259E4, online_newitem_801259e4, "online_newitem_801259e4");

extern "C" void online_itemfx_8010cbc8(CpuContext* ctx) {
    using namespace ShareCode;
    const uint32_t who = ctx->gpr[3], item = ctx->gpr[4], step = ctx->gpr[5];
    if (g_shared && !g_ghost && step == 2 && item >= 0x1F5 && PlayerNumber(who) >= 0 && Mem::Read32(who + kStateNow) == 2)
        Say("z", Row({int64_t(item), Hundred(GetF(who + kAimAt)), Hundred(GetF(who + kAimAt + 4)), Hundred(GetF(who + kAimAt + 8))}));
    func_8010CBC8(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8010CBC8, online_itemfx_8010cbc8, "online_itemfx_8010cbc8");

// A friend's spell needs a caster on this PC. The chalice never casts anything itself, so it stands in.
extern "C" void online_fxsource_8006a1b0(CpuContext* ctx) {
    using namespace ShareCode;
    if (g_ghost) ctx->gpr[5] = Mem::Read32(kChalice);
    func_8006A1B0(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8006A1B0, online_fxsource_8006a1b0, "online_fxsource_8006a1b0");

extern "C" void online_damage_8010d700(CpuContext* ctx) {
    using namespace ShareCode;
    if (ctx->gpr[4] != 0 && ctx->gpr[4] == Mem::Read32(kChalice)) {
        Note("a friend's spell " + std::to_string(ctx->gpr[5]) + " reaches player " + std::to_string(PlayerNumber(ctx->gpr[3])));
        if (PlayerNumber(ctx->gpr[3]) < 0) return;
        ctx->gpr[4] = ctx->gpr[3];
    }
    func_8010D700(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8010D700, online_damage_8010d700, "online_damage_8010d700");

extern "C" void online_combi_8010b9b8(CpuContext* ctx) { ShareCode::Search(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8010B9B8, online_combi_8010b9b8, "online_combi_8010b9b8");

extern "C" void online_window_8009d69c(CpuContext* ctx) {
    using namespace ShareCode;
    const uint32_t window = ctx->gpr[3];
    const bool ours = Mem::Read32(window + kWindowIndex) == kExitWindow && Mem::Read32(window + kWindowActive);
    if (!ours || g_leader.empty()) {
        const bool open = ours && Mem::Read32(window + kWindowState) == 1;
        if (ours && g_toldExit) func_8009D69C(ctx); else TalkWindow(ctx);
        if (!open || !g_shared || !g_toldExit || Mem::Read32(window + kWindowState) == 1) return;
        const auto registers = std::make_unique<CpuContext>(*ctx);
        ctx->gpr[1] -= 0x100;
        g_out.Set("q", Row({int64_t(int32_t(Call(ctx, 0x800B94DC, {window, 0})))}));
        g_any = true;
        *ctx = *registers;
        return;
    }
    if (g_answered && Mem::Read32(window + kWindowState) == 1) {
        const auto registers = std::make_unique<CpuContext>(*ctx);
        ctx->gpr[1] -= 0x100;
        Call(ctx, 0x800B94EC, {window, 0, uint32_t(g_answer)});
        Call(ctx, 0x8009B4F0, {window, 0});
        *ctx = *registers;
    }
    const uint32_t buttons = Mem::Read32(window + kWindowButtons);
    Mem::Write32(window + kWindowButtons, 0);
    func_8009D69C(ctx);
    Mem::Write32(window + kWindowButtons, buttons);
}
REGISTER_NATIVE_FUNCTION_AS(0x8009D69C, online_window_8009d69c, "online_window_8009d69c");

extern "C" void online_cursor_800143a4(CpuContext* ctx) {
    using namespace ShareCode;
    const int which = int(ctx->gpr[4]) - kFriendCircle;
    if (which < 0 || which >= 8) { func_800143A4(ctx); return; }
    for (uint32_t i = 0; i < 3; ++i) { PutF(ctx->gpr[5] + i * 4, g_circles[which].at[i]); PutF(ctx->gpr[6] + i * 4, i == 1 ? 1.0f : 0.0f); }
}
REGISTER_NATIVE_FUNCTION_AS(0x800143A4, online_cursor_800143a4, "online_cursor_800143a4");

#endif // RECOMP_PROJECT_FFCC
