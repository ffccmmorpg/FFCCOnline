#include "online_monsters.h"
#include "online_level.h"

#include "online_draw.h"
#include "online_json.h"
#include "online_map.h"
#include "online_prizes.h"
#include "online_share.h"
#include "online_stand.h"
#include "online_talk.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_801278DC(CpuContext* ctx);   // CGPrgObj::onFrame: a character's turn, thinking included
extern "C" void func_8011A290(CpuContext* ctx);   // CGMonObj::onFramePreCalc: where a monster decides
extern "C" void func_80127838(CpuContext* ctx);   // CGPrgObj::changeStat(state, subState, arg)
extern "C" void func_8010F5BC(CpuContext* ctx);   // CGCharaObj::addHp(delta, source)
extern "C" void func_80069D20(CpuContext* ctx);   // CFlatRuntime2::resetSpawnBit(part): the dead may come back
extern "C" void func_801105D0(CpuContext* ctx);   // CGCharaObj::setSta(status, frames)

namespace FfccOnline {
namespace MonsterCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc (gobject, charaobj, monobj).
constexpr uint32_t kGameAt = 0x8021EEC0u, kPartyAt = kGameAt + 0xC5B0, kMonstersAt = kGameAt + 0xC5D0;
constexpr uint32_t kDungeonPart = kGameAt + 8 + 0x13CE, kSpawnBits = 0x80299F60u + 0x12F0;     // which dead monsters stay away
constexpr uint32_t kUsualThinking = 0x80212A1Cu;                                               // funcsDefault; bosses have their own
constexpr uint32_t kMoveVector = 0x8007DE04, kSetRepop = 0x80113960, kOnDamaged = 0x801170E0;
constexpr uint32_t kWork = 0x58, kPlace = 0x15C, kPlaceBefore = 0x168, kTurnNow = 0x1A8, kTurnTo = 0x1B4, kState = 0x520, kSubState = 0x52C, kSubFrame = 0x530, kReturns = 0x6D6, kAim = 0x66C;
constexpr uint32_t kDontThink = 0x6C1, kTarget = 0x6C4, kFuncs = 0x708, kPhase = 0x6D0, kDamaged = 9 * 12;
constexpr uint32_t kWorkSlot = 0x8, kWorkKind = 0x10, kWorkMaxHp = 0x1A, kWorkHp = 0x1C, kWorkStatus = 0x3E;
constexpr int kCount = 64;

struct Monster {
    float x = 0, y = 0, z = 0, turn = 0;
    int hp = 0, maxHp = 0, phase = 0;
    bool known = false;             // the host has told where it is
    int hitAt = -1000, sentAt = -1000, movedAt = -1000;
    int deadAt = 0;                 // since when it lies dead; on the other PCs: since when it lives here and not at the host's, or the other way round
    float sentX = 0, sentZ = 0;
};
Monster g_monsters[kCount];
int g_now = 0, g_entered = 0, g_endAt = -1000;
bool g_shared = false;              // somebody of the caravan is here too
bool g_replaying = false;           // what happens now was told by somebody else
std::string g_where, g_host;          // g_host: whose PC decides for all monsters here
Json g_events = Json::List();
size_t g_eventCount = 0;

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
uint32_t Object(int slot) { const uint32_t o = Mem::Read32(kMonstersAt + uint32_t(slot) * 4); return Valid(o) && Valid(Mem::Read32(o + kWork)) ? o : 0; }
uint32_t Work(uint32_t object) { return Mem::Read32(object + kWork); }
int Kind(uint32_t object) { return int(Mem::Read32(Work(object) + kWorkKind)); }
int Hp(uint32_t object) { return Mem::Read16(Work(object) + kWorkHp); }
bool Usual(uint32_t object) { return Mem::Read32(object + kFuncs) == kUsualThinking; }
int SlotOf(uint32_t object) {
    for (int i = 0; i < kCount; ++i) if (Mem::Read32(kMonstersAt + uint32_t(i) * 4) == object) return Object(i) ? i : -1;
    return -1;
}
struct Home { bool known = false; float x = 0, z = 0; };
struct Homes { std::array<Home, kCount> at; int first = 0; };       // first: how many slots the level itself filled
std::map<std::string, Homes> g_homes;                               // kept: who is dead already does not stand anywhere the next time
Homes* g_home = nullptr;
constexpr int64_t kLater = 1000000, kNumber = 2000000;
constexpr float kSame = 12;
void NoteHomes() {
    if (g_now - g_entered > 10 && g_home) return;
    const bool fresh = g_home == nullptr;                            // on every visit: a level changes with the years
    int players = 0;
    for (uint32_t i = 0; i < 4; ++i) players += Valid(Mem::Read32(kPartyAt + i * 4));
    g_home = &g_homes[g_where + "|" + std::to_string(players)];
    for (int i = 0; i < kCount; ++i) if (const uint32_t o = Object(i); o && (fresh || !g_home->at[size_t(i)].known)) {
        g_home->at[size_t(i)] = {true, GetF(o + kPlace), GetF(o + kPlace + 8)};
        g_home->first = std::max(g_home->first, i + 1);
    }
}

bool Follows(int slot) { return g_shared && !g_host.empty() && g_monsters[slot].known; }

// What a monster's state means here (CGMonObj::onFrameStat).
bool Wanders(int s) { return s == 0 || s == 3 || s == 0x10 || s == 0x11 || s == 0x1C || s == 0x1D || s == 0x1E || s == 0x21; }
bool Attacks(int s) { return s >= -14 && s <= -5; }
bool Reacts(int s) { return s == 4 || s == 0xA || s == 0x19 || s == 0x1A; }                     // to being hit
bool Appears(int s) { return s == 0x16 || s == 0x17 || s == 0x18 || (s >= 0x32 && s <= 0x36); }

Json Row(std::initializer_list<int64_t> values) { Json j = Json::List(); for (const int64_t v : values) j.Add(v); return j; }
int64_t Hundred(float f) { return std::isfinite(f) ? int64_t(std::llround(f * 100)) : 0; }
void Event(Json row) { if (g_eventCount < 300) { g_events.Add(std::move(row)); ++g_eventCount; } }
enum { kEventState = 1, kEventHit = 2, kEventStatus = 3, kEventDead = 4 };

struct Replaying { bool before = std::exchange(g_replaying, true); ~Replaying() { g_replaying = before; } };
void ChangeState(CpuContext* ctx, uint32_t object, int state, int sub, int arg) {
    Replaying r;
    GameCall(ctx, 0x80127838, object, uint32_t(state), uint32_t(sub), uint32_t(arg));
}
// A boss breaks up as it is hurt: every kind has its own function for that (MonAiFuncTable::damaged).
void Break(CpuContext* ctx, uint32_t object) {
    const uint32_t entry = Mem::Read32(object + kFuncs) + kDamaged, function = Mem::Read32(entry + 8);
    if (Usual(object) || !Valid(function) || int32_t(Mem::Read32(entry + 4)) >= 0) return;
    Replaying r;
    GameCall(ctx, function, object);
}
// by: the friend who did it, when this PC decides what the monster makes of it.
void Hurt(CpuContext* ctx, uint32_t object, int amount, uint32_t by = 0) {
    { Replaying r; GameCall(ctx, 0x8010F5BC, object, uint32_t(-amount), 0); }
    if (by && Hp(object) > 0) { Everybody all; GameCall(ctx, kOnDamaged, object, by); return; }
    Break(ctx, object);
}

Json Names(uint64_t slots) { Json list = Json::List(); for (int i = 0; i < kCount; ++i) if (slots >> i & 1) list.Add(MonsterName(i)); return list; }
uint64_t Slots(const Json& names) { uint64_t out = 0; for (const Json& n : names.Items()) if (const int i = MonsterSlot(n.Int()); i >= 0) out |= 1ull << i; return out; }
uint64_t Dead() {
    const int part = int16_t(Mem::Read16(kDungeonPart));
    if (part < 0 || part >= 9) return 0;
    return uint64_t(Mem::Read32(kSpawnBits + uint32_t(part) * 8)) << 32 | Mem::Read32(kSpawnBits + uint32_t(part) * 8 + 4);
}
void KeepDead(CpuContext* ctx, uint64_t theirs) {
    const int part = int16_t(Mem::Read16(kDungeonPart));
    const uint64_t mine = Dead();
    if (LevelEnding() || part < 0 || part >= 9 || (theirs & ~mine) == 0) return;
    for (int i = 0; i < kCount; ++i) {
        if (!((theirs & ~mine) >> i & 1)) continue;
        const uint32_t object = Object(i);
        if (object && Hp(object) > 0 && g_now - g_entered > 75) { Hurt(ctx, object, Hp(object)); continue; }
        const uint64_t bits = Dead() | 1ull << i;
        Mem::Write32(kSpawnBits + uint32_t(part) * 8, uint32_t(bits >> 32));
        Mem::Write32(kSpawnBits + uint32_t(part) * 8 + 4, uint32_t(bits));
        if (object && Hp(object) > 0) { Replaying r; ShareKeyOf(ctx, object); GameCall(ctx, kSetRepop, object, 1); }    // killed before this player came
    }
}

// It has fallen, is out of sight and will be back.
bool Gone(uint32_t object) { return Mem::Read32(object + kState) == 9 && Mem::Read32(object + kSubState) == 2 && Mem::Read16(object + kReturns) != 0 && Mem::Read32(object + kSubFrame) > 0; }

void Hear(CpuContext* ctx, const Told& t) {
    const Json& m = *t.what;
    if (t.from == g_host) for (const Json& row : m["o"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 8) continue;
        const int slot = MonsterSlot(v[0].Int());
        const uint32_t object = slot >= 0 ? Object(slot) : 0;
        if (!object || v[1].Int() != Kind(object)) continue;
        Monster& mon = g_monsters[slot];
        mon.known = true;
        // A boss's helpers come back by themselves after a while. When, the host says: not before its own, and not later.
        if (Hp(object) > 0 || v[6].Int() <= 0 || LevelEnding() || !Gone(object)) mon.deadAt = 0;
        else if (!mon.deadAt) mon.deadAt = g_now;
        else if (g_now - mon.deadAt > 75) {
            mon.deadAt = 0;
            RT_LOG(RT_TAG_OS) << "online: monster " << slot << " is back at the host's" << std::endl;
            Replaying r;
            GameCall(ctx, kSetRepop, object, 0);
        }
        if (std::hypot(float(v[2].Int()) / 100 - mon.x, float(v[4].Int()) / 100 - mon.z) > 0.5f) mon.movedAt = g_now;
        mon.x = float(v[2].Int()) / 100; mon.y = float(v[3].Int()) / 100; mon.z = float(v[4].Int()) / 100; mon.turn = float(v[5].Int()) / 100;
        mon.phase = v.size() > 8 ? int(v[8].Int()) : 0;
        mon.hp = int(std::clamp<int64_t>(v[6].Int(), 0, 65535)); mon.maxHp = int(std::clamp<int64_t>(v[7].Int(), 1, 65535));
    }
    for (const Json& row : m["e"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 4) continue;
        const int what = int(v[0].Int()), slot = MonsterSlot(v[1].Int());
        const uint32_t object = slot >= 0 ? Object(slot) : 0;
        if (!object || v[2].Int() != Kind(object) || Hp(object) == 0) continue;
        const int a = int(std::clamp<int64_t>(v[3].Int(), -65535, 65535));
        if (what == kEventHit && a > 0) g_monsters[slot].hitAt = g_now;      // the host's next word on its health may still be from before this blow
        if (what == kEventHit && a > 0) Hurt(ctx, object, a, Follows(slot) || v.size() < 5 ? 0 : Stand(t.from + "/" + std::to_string(v[4].Int())));
        if (what == kEventDead) Hurt(ctx, object, Hp(object));
        if (what == kEventStatus && v.size() >= 5 && a >= 0 && a < 39) {
            Replaying r;
            GameCall(ctx, 0x801105D0, object, uint32_t(a), uint32_t(std::clamp<int64_t>(v[4].Int(), 0, 65535)));
        }
        if (what == kEventState && v.size() >= 9) {
            const bool theirs = g_host == t.from;
            if (!Usual(object) && (!theirs || (a == 0 && Mem::Read32(object + kState) == 0))) continue;
            if (Usual(object) && !(Reacts(a) || (theirs && (Attacks(a) || Appears(a))))) continue;
            if (theirs) Mem::Write32(object + kTarget, 0xFFFFFFFFu);
            if (theirs) for (uint32_t i = 0; i < 3; ++i) PutF(object + kAim + i * 4, float(v[6 + i].Int()) / 100);
            ChangeState(ctx, object, a, int(std::clamp<int64_t>(v[4].Int(), 0, 8)), int(std::clamp<int64_t>(v[5].Int(), 0, 255)));
        }
    }
    if (const uint64_t dead = Slots(m["d"])) KeepDead(ctx, dead);
    if (const uint64_t fallen = t.from == g_host && !LevelEnding() ? Slots(m["l"]) : 0) for (int slot = 0; slot < kCount; ++slot) {
        const uint32_t object = fallen >> slot & 1 ? Object(slot) : 0;
        Monster& mon = g_monsters[slot];
        if (!object) continue;
        if (Hp(object) == 0) { mon.deadAt = 0; if (Gone(object)) Mem::Write32(object + kSubFrame, 1); continue; }     // its time begins anew: it waits for the host's
        if (!mon.deadAt) mon.deadAt = g_now;                      // our own may only just have come: once more, then it is so
        else if (g_now - mon.deadAt > 40 && g_now - g_entered > 75) { mon.deadAt = 0; RT_LOG(RT_TAG_OS) << "online: monster " << slot << " is dead at the host's" << std::endl; Hurt(ctx, object, Hp(object)); }
    }
}

// One PC decides for all monsters: the host's, or while nothing is heard from it the first of the others.
void ChooseHost(const Scene& around) {
    struct Heard { int64_t time = 0; int at = 0; };
    static std::map<std::string, Heard> heard;
    std::string best = around.me, host = around.host;
    for (const Traveller& t : around.others) {
        if (t.caravan != around.caravan) continue;
        Heard& h = heard[t.id];
        if (h.time != t.time || h.at > g_now) h = {t.time, g_now};
        const bool silent = g_now - h.at > 75;
        if (silent && t.id == host) host.clear();
        if (!silent && t.id < best) best = t.id;
    }
    if (host.empty()) host = best;
    const std::string now = host == around.me ? "" : host;
    static bool chosen = false;
    if (now == g_host && chosen) return;
    chosen = true;
    RT_LOG(RT_TAG_OS) << "online: monsters are run by " << (now.empty() ? "this PC" : now) << std::endl;
    g_host = now;
    for (Monster& m : g_monsters) { m.known = false; m.sentAt = -1000; m.deadAt = 0; }
}

void Tells() {
    Json rows = Json::List();
    size_t count = 0;
    uint64_t fallen = 0;            // a boss's helpers are not among those that stay away: who was still loading when one died has it alive
    if (g_host.empty()) for (int slot = 0; slot < kCount; ++slot) {
        const uint32_t object = Object(slot);
        Monster& mon = g_monsters[slot];
        if (!object || Hp(object) == 0) {
            if (!object || Mem::Read32(object + kState) != 9) mon.deadAt = 0;
            else if (!mon.deadAt) mon.deadAt = g_now;
            else if (g_now - mon.deadAt > 50) fallen |= 1ull << slot;
            continue;
        }
        mon.deadAt = 0;
        const float x = GetF(object + kPlace), z = GetF(object + kPlace + 8);
        const bool moved = std::hypot(x - mon.sentX, z - mon.sentZ) > 0.5f;
        if (g_now - mon.sentAt < (moved ? 2 : 20)) continue;
        mon.sentAt = g_now; mon.sentX = x; mon.sentZ = z;
        rows.Add(Row({MonsterName(slot), Kind(object), Hundred(x), Hundred(GetF(object + kPlace + 4)), Hundred(z), Hundred(GetF(object + kTurnNow)),
                      Hp(object), Mem::Read16(Work(object) + kWorkMaxHp), Mem::Read32(object + kPhase)}));
        ++count;
    }
    const uint64_t dead = Dead();
    static uint64_t toldDead = 0;
    static int toldAt = 0;
    const bool tellDead = dead && !LevelEnding() && (dead != toldDead || g_now - toldAt > 50 || g_now < toldAt);
    static int fallenAt = 0;
    const bool tellFallen = fallen && !LevelEnding() && (g_now - fallenAt > 50 || g_now < fallenAt);
    if (!count && !g_eventCount && !tellDead && !tellFallen) return;
    Json m;
    m.Set("a", g_where).Set("o", std::move(rows)).Set("e", std::exchange(g_events, Json::List()));
    g_eventCount = 0;
    if (tellDead) {
        m.Set("d", Names(dead));
        toldDead = dead; toldAt = g_now;
    }
    if (tellFallen) { m.Set("l", Names(fallen)); fallenAt = g_now; }
    Tell(m);
}

// The copy of a monster on every other PC than the host's: after its own frame's preparations, go where the host has it.
void Follow(CpuContext* ctx, uint32_t object, Monster& mon) {
    if (Hp(object) == 0) return;
    Mem::Write32(object + kTarget, 0xFFFFFFFFu);
    if (g_now - mon.hitAt > 25 && mon.hp > 0) {
        Mem::Write16(Work(object) + kWorkMaxHp, uint16_t(mon.maxHp));
        Mem::Write16(Work(object) + kWorkHp, uint16_t(std::min(mon.hp, mon.maxHp)));
    }
    int state = int32_t(Mem::Read32(object + kState));
    const bool boss = !Usual(object);
    if (boss && mon.phase > int32_t(Mem::Read32(object + kPhase)) && g_now % 25 == 0) Break(ctx, object);
    if (!boss && Wanders(state) && state != 0) { ChangeState(ctx, object, 0, 0, 0); state = 0; }
    const float dx = mon.x - GetF(object + kPlace), dy = mon.y - GetF(object + kPlace + 4), dz = mon.z - GetF(object + kPlace + 8);
    const float gap = std::hypot(dx, dz);
    if (gap > 70) {
        PutF(object + kPlace, mon.x); PutF(object + kPlace + 4, mon.y); PutF(object + kPlace + 8, mon.z);
        return;
    }
    if (!boss && state == 0 && gap > 1.5f) {
        const uint32_t v = Scratch() + 0x5200;
        PutF(v, dx); PutF(v + 4, dy); PutF(v + 8, dz);
        ctx->fpr[1].d = std::min(gap * 0.22f, 5.0f);
        ctx->gpr[8] = 1;
        GameCall(ctx, kMoveVector, object, v, 1, 1, 0);
    } else {
        PutF(object + kTurnTo, mon.turn);
        if (boss && gap > 0.5f && g_now - mon.movedAt > 5) GameCall(ctx, 0x8007DEF8, object, 1);     // CancelMove: its charge is over
        if (gap > (boss ? 0.5f : 1.5f)) for (const uint32_t at : {kPlace, kPlaceBefore}) {
            PutF(object + at, GetF(object + kPlace) + dx * 0.1f * (at == kPlace)); PutF(object + at + 8, GetF(object + kPlace + 8) + dz * 0.1f * (at == kPlace));
        }
    }
}

} // namespace MonsterCode

int64_t MonsterName(int slot) {
    using namespace MonsterCode;
    if (!g_home || slot < 0 || slot >= kCount) return kNumber + slot;
    if (slot >= g_home->first) return kLater + slot - g_home->first;        // came later: everywhere in the same order
    const Home& h = g_home->at[size_t(slot)];
    if (!h.known) return kNumber + slot;
    int64_t twin = 0;                                                       // several in one place
    for (int i = 0; i < slot; ++i) if (const Home& o = g_home->at[size_t(i)]; o.known && std::hypot(o.x - h.x, o.z - h.z) < kSame) ++twin;
    const auto part = [](float f) { return int64_t(std::clamp(std::lround(f) + 32768L, 0L, 65535L)); };
    return -(1 + twin + 64 * (part(h.x) + 65536 * part(h.z)));
}
int MonsterSlot(int64_t name) {
    using namespace MonsterCode;
    if (name >= kNumber) return name < kNumber + kCount ? int(name - kNumber) : -1;
    if (!g_home) return -1;
    if (name >= kLater) return name - kLater + g_home->first < kCount ? int(name - kLater) + g_home->first : -1;
    if (name >= 0) return -1;
    const int64_t n = -name - 1;
    int64_t twin = n % 64;
    const float x = float(n / 64 % 65536 - 32768), z = float(n / 64 / 65536 - 32768);
    int found = -1;
    float best = kSame;
    for (int i = 0; i < kCount; ++i) if (const Home& h = g_home->at[size_t(i)]; h.known) {
        const float gap = std::hypot(h.x - x, h.z - z);
        if (twin ? gap < kSame && twin-- == 0 : gap < best) { found = i; best = gap; }
    }
    return found;
}

bool LevelEnding() { return MonsterCode::g_now - MonsterCode::g_endAt < 100; }
void ForgetLevel() {
    using namespace MonsterCode;
    for (uint32_t i = 0; i < 9 * 8; i += 4) Mem::Write32(kSpawnBits + i, 0);
    LevelForget();
    ShareForget();
    g_endAt = g_now;
}

void MonstersGone(bool prizesStay) {
    using namespace MonsterCode;
    if (g_shared && g_eventCount) Tell(Json().Set("a", g_where).Set("e", g_events));      // the last blow may start the ending at once
    for (Monster& m : g_monsters) m = Monster();
    g_shared = false;
    g_events = Json::List();
    g_eventCount = 0;
    g_where.clear(); g_host.clear();
    LevelGone();
    ShareGone();
    if (!prizesStay) PrizesGone();
}

void MonstersFrame(CpuContext* ctx, const Scene& around, const std::string& area) {
    using namespace MonsterCode;
    ++g_now;
    if (g_where != area) { MonstersGone(g_where.empty()); g_where = area; g_entered = g_now; g_home = nullptr; NoteHomes(); TakeTold(); return; }
    NoteHomes();
    bool company = around.area == area &&
        std::any_of(around.others.begin(), around.others.end(), [&](const Traveller& t) { return t.caravan == around.caravan; });
    std::vector<Told> told;
    if (company || g_shared) for (Told& t : TakeTold()) if ((*t.what)["a"].Text() == area) told.push_back(std::move(t));
    company = company || !told.empty();              // where they went is often their last word before they are gone
    if (!company) {
        if (g_shared) { for (Monster& m : g_monsters) m.known = false; g_host.clear(); g_shared = false; }
        ShareAlone(ctx);
        LevelGone();
        g_events = Json::List(); g_eventCount = 0;
        return;
    }
    if (!g_shared) RT_LOG(RT_TAG_OS) << "online: sharing the monsters of " << area << std::endl;
    g_shared = true;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    ChooseHost(around);
    for (const Told& t : told) { StandsHear(ctx, t); Hear(ctx, t); ShareHear(ctx, t, around); TalkHear(t); MapHear(ctx, t); LevelHear(ctx, t); PrizesHear(t, around); }
    ShareFrame(ctx, around, area);
    LevelFrame(ctx, around, area);
    PrizesFrame(ctx, around, area);
    Tells();
    static const bool log = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr;
    if (log && g_now % 12 == 0)
        for (int i = 0; i < kCount; ++i) if (const uint32_t o = Object(i); o && (GetF(o + kPlace) != 0 || GetF(o + kPlace + 8) != 0)) {
            const Monster& m = g_monsters[i];
            RT_LOG(RT_TAG_OS) << "mon " << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()
                              << " " << i << " " << (g_host.empty() ? around.me : g_host) << " " << int32_t(Mem::Read32(o + kTarget)) << " " << GetF(o + kPlace) << " " << GetF(o + kPlace + 8)
                              << " hp " << Hp(o) << " st " << int32_t(Mem::Read32(o + kState)) << " phase " << Mem::Read32(o + kPhase) << std::hex << " shown " << Mem::Read32(o + 0x60) << " node " << Mem::Read32(o + 0x98) << " still " << int(Mem::Read8(o + 0x6B9)) << int(Mem::Read8(o + kDontThink)) << " bits " << Mem::Read32(o + 0x63C) << std::dec
                              << " frame " << Mem::Read32(o + 0x528) << " far " << int(GetF(o + 0x5D0)) << " " << int(GetF(o + 0x5D4)) << " " << int(GetF(o + 0x5D8)) << std::endl;
        }
    *ctx = *registers;
}

} // namespace FfccOnline

using namespace FfccOnline;

// Enemies on the host's PC think and act with every friend among the players; elsewhere they only follow.
extern "C" void online_monframe_801278dc(CpuContext* ctx) {
    using namespace MonsterCode;
    const int slot = g_shared ? SlotOf(ctx->gpr[3]) : -1;
    if (slot < 0 || Follows(slot)) { func_801278DC(ctx); return; }
    const uint32_t object = ctx->gpr[3];
    Everybody all;
    if (const int32_t target = int32_t(Mem::Read32(object + kTarget)); target >= 0 && (target > 3 || !Mem::Read32(kPartyAt + uint32_t(target) * 4))) Mem::Write32(object + kTarget, 0xFFFFFFFFu);
    func_801278DC(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801278DC, online_monframe_801278dc, "online_monframe_801278dc");

extern "C" void online_monthink_8011a290(CpuContext* ctx) {
    using namespace MonsterCode;
    const uint32_t object = ctx->gpr[3];
    const int slot = g_shared ? SlotOf(object) : -1;
    if (slot < 0 || !Follows(slot)) { func_8011A290(ctx); return; }
    const uint8_t before = Mem::Read8(object + kDontThink);
    Mem::Write8(object + kDontThink, 1);
    func_8011A290(ctx);
    Mem::Write8(object + kDontThink, before);
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    Follow(ctx, object, g_monsters[slot]);
    *ctx = *registers;
}
REGISTER_NATIVE_FUNCTION_AS(0x8011A290, online_monthink_8011a290, "online_monthink_8011a290");

extern "C" void online_changestat_80127838(CpuContext* ctx) {
    using namespace MonsterCode;
    const uint32_t object = ctx->gpr[3];
    const int state = int32_t(ctx->gpr[4]), sub = int32_t(ctx->gpr[5]), arg = int32_t(ctx->gpr[6]);
    ShareState(object, state);
    const int slot = g_shared && !g_replaying ? SlotOf(object) : -1;
    if (slot >= 0 && state == 9) Event(Row({kEventDead, MonsterName(slot), Kind(object), 0}));
    if (slot >= 0 && (Usual(object) ? Reacts(state) || (!Follows(slot) && (Attacks(state) || Appears(state))) : !Follows(slot) && state != 9)) {
        const int32_t target = int32_t(Mem::Read32(object + kTarget));
        const uint32_t friends = target > 0 ? StandAt(target) : 0, aim = friends ? friends : target >= 0 && target < 4 ? Mem::Read32(kPartyAt + uint32_t(target) * 4) : 0;
        const uint32_t at = friends || Valid(aim) ? aim + kPlace : object + kPlace;
        Event(Row({kEventState, MonsterName(slot), Kind(object), state, sub, arg, Hundred(GetF(at)), Hundred(GetF(at + 4)), Hundred(GetF(at + 8))}));
    }
    func_80127838(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80127838, online_changestat_80127838, "online_changestat_80127838");

extern "C" void online_addhp_8010f5bc(CpuContext* ctx) {
    using namespace MonsterCode;
    const uint32_t object = ctx->gpr[3], source = ctx->gpr[5];
    const int32_t delta = int32_t(ctx->gpr[4]);
    if (delta < 0 && TalkHolding()) for (uint32_t i = 0; i < 4; ++i) if (Mem::Read32(kPartyAt + i * 4) == object) return;     // waiting for a friend must not hurt
    const int slot = g_shared && !g_replaying && delta < 0 && source ? SlotOf(object) : -1;
    if (slot >= 0) {
        for (uint32_t i = 0; i < 4; ++i) if (Mem::Read32(kPartyAt + i * 4) == source) {
            Event(Row({kEventHit, MonsterName(slot), Kind(object), -delta, int64_t(i)}));
            g_monsters[slot].hitAt = g_now;
            break;
        }
    }
    func_8010F5BC(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8010F5BC, online_addhp_8010f5bc, "online_addhp_8010f5bc");

extern "C" void online_setsta_801105d0(CpuContext* ctx) {
    using namespace MonsterCode;
    const uint32_t object = ctx->gpr[3], status = ctx->gpr[4];
    const int32_t frames = int32_t(ctx->gpr[5]);
    const int slot = g_shared && !g_replaying && frames > 0 && status < 39 ? SlotOf(object) : -1;
    if (slot >= 0 && Mem::Read16(Work(object) + kWorkStatus + status * 2) == 0)
        Event(Row({kEventStatus, MonsterName(slot), Kind(object), int64_t(status), frames}));
    func_801105D0(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801105D0, online_setsta_801105d0, "online_setsta_801105d0");

extern "C" void online_revive_80069d20(CpuContext* ctx) {
    if (int32_t(ctx->gpr[4]) == -1) MonsterCode::g_endAt = MonsterCode::g_now;
    func_80069D20(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80069D20, online_revive_80069d20, "online_revive_80069d20");

#endif // RECOMP_PROJECT_FFCC
