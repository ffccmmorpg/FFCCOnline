#include "../ffcc_wide.h"
#include "online_stand.h"

#include "online_draw.h"
#include "online_json.h"
#include "online_monsters.h"
#include "online_scale.h"
#include "online_share.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8006A500(CpuContext* ctx);   // CFlatRuntime2::PutParticleWork
extern "C" void func_8006A148(CpuContext* ctx);   // CFlatRuntime2::EndParticleSlot(slot, force)
extern "C" void func_8006A0E8(CpuContext* ctx);   // CFlatRuntime2::DeleteParticleSlot(slot, force)
extern "C" void func_80127650(CpuContext* ctx);   // CGPrgObj::playSe3D(sound, volume, distance, pitch, position)
extern "C" void func_80111508(CpuContext* ctx);   // CGCharaObj::onHitParticle(effect, kind, node, collider, position, PPPIFPARAM*)
extern "C" void func_8010D700(CpuContext* ctx);   // CGCharaObj::onDamage(source, item, collider, kind, position)
extern "C" void func_800143A4(CpuContext* ctx);   // CGame::GetTargetCursor(player, Vec&, Vec&)
void FfccOnlineNamesBelow(CpuContext* ctx);
extern "C" void func_8009BEDC(CpuContext* ctx);   // CMesMenu::onDraw: a player's face, name and hearts
extern "C" void func_800A39C4(CpuContext* ctx);   // CRingMenu::onDraw: the chosen command
extern "C" void func_800A4C3C(CpuContext* ctx);   // CRingMenu::onCalc
extern "C" void func_800A2DD4(CpuContext* ctx);   // CRingMenu::DrawIcon: the arrow to somebody outside the picture

namespace FfccOnline {
namespace StandCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc (gobject, charaobj, gobjwork, partMng).
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kWorks = kGameAt + 0xC5C0, kMonsters = kGameAt + 0xC5D0, kOnePlayer = kGameAt + 8, kChalice = kGameAt + 0xC7D0;
constexpr uint32_t kId = 0x30, kWorkOf = 0x58, kShownBits = 0x60, kNodeBits = 0x98, kPad = 0xE2, kModel = 0xF8, kFall = 0x104, kShift = 0x138, kAt = 0x15C, kWas = 0x168;
constexpr uint32_t kTurnAt = 0x1A8, kTurnGoal = 0x1B4, kStateNow = 0x520, kStateFrame = 0x528, kSub = 0x52C, kSpell = 0x560, kSlots = 0x564, kReleased = 0x660, kCharged = 0x668;
constexpr uint32_t kAimAt = 0x66C, kAimGoal = 0x678, kSword = 0x684, kLinks = 0x6A8, kCarries = 0x6F0, kCommandMode = 0x6F4, kPlayerSize = 0x6F8, kWorkSize = 0xC30;
constexpr uint32_t kWorkId = 0x14, kMaxHp = 0x1A, kHp = 0x1C, kStrength = 0x1E, kStatus = 0x3E, kBag = 0xB6, kCommands = 0x204, kJoined = 0x214, kChosen = 0x224, kSeatOf = 0x3B4;
constexpr uint32_t kName = 0x3CA, kTribe = 0x3E0, kGender = 0x3E2, kLook = 0x3E4, kCommandCount = 0xBAA, kCursorAt = 0xBAC;
constexpr uint32_t kFlat = 0x80299F60u, kFx = kFlat + 0x16CC, kFxBank = kFlat + 0x1738, kFxNumber = kFlat + 0x173C, kFxAt = kFlat + 0x1740, kFxTurn = kFlat + 0x174C, kFxScale = kFlat + 0x1758, kFxGoal = kFlat + 0x1764;
constexpr uint32_t kFxMade = 0x80275EE8u + 0x2A18, kFxSize = 0x158, kFxCount = 0x180, kFxBanks = 0x80275EE8u + 0x22E18;
constexpr int kMost = 8, kStatuses = 39, kCursors = 16;       // kCursors: from here on GetTargetCursor means a friend

struct Friend {
    std::string key;
    int index = 0, seat = -1, colour = -1;      // colour: what the friend's PC says; -1: nothing yet
    bool dressed = false, fresh = true;
    double clock = 0;
    FriendAim aim;
    bool aiming = false;
    int state = 0, sub = 0;
    int64_t statuses = 0;
    std::vector<int64_t> about;                 // the last "w"
    std::deque<std::vector<int64_t>> due;       // effects and sounds, in order
    std::map<int64_t, uint32_t> slots;          // the friend's effect slots -> ours
    std::set<int64_t> running;
};
std::map<std::string, std::unique_ptr<Friend>> g_friends;
int64_t g_time = 0;                             // the clock our own effects are told by
int g_onlyOurs = 0;
int g_quiet = 0, g_victim = 0;                  // g_victim: something we did is hitting somebody, and what comes of it is told too
uint32_t g_source = 0;                          // the friend whose effect is hitting
std::string g_area;
Json g_out = Json::List();
size_t g_count = 0;
std::map<uint32_t, Json> g_lasting;             // our effects that last, for whoever comes later

// The game's colours go with a player's place: blue, red, green, yellow. Everybody is first on their own PC, so here a player
// has a colour besides the place, and it is the same on every PC.
int g_colour[4] = {0, 1, 2, 3};                 // of the players on this PC
bool g_coloured = false;                        // out with a caravan
int g_painting = -1;                            // the friend whose effect is being made
int g_frame = -1;                               // the colour of the corner that is being drawn
struct Ring { std::array<uint32_t, 41> made; uint32_t number; int who, colour; };       // who: 0-3 a place, from 4 on a friend
std::map<uint32_t, Ring> g_rings;               // by effect slot: what is there in somebody's colour

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
uint32_t Object(int index) { return Scratch() + 0x10000 + uint32_t(index) * 0x2000; }
uint32_t WorkFor(int index) { return Object(index) + 0x1000; }
bool IsStand(uint32_t o) { return o >= Object(0) && o < Object(kMost); }
uint32_t Player(uint32_t i) { const uint32_t o = Mem::Read32(kParty + i * 4); return Valid(o) && Valid(Mem::Read32(o + kWorkOf)) ? o : 0; }
bool OnePlayer() { return Mem::Read8(kOnePlayer) != 0; }
int Ours(uint32_t object) { for (uint32_t i = 0; i < 4; ++i) if (object && Player(i) == object) return StandsMoogle(object) ? -1 : int(i); return -1; }
uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}
int64_t Whole(float f) { return std::isfinite(f) ? int64_t(std::llround(std::clamp(f, -1e6f, 1e6f) * 100)) : 0; }
float Part(int64_t v) { return float(std::clamp<int64_t>(v, -100000000, 100000000)) / 100; }
bool Logs() { static const bool on = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr; return on; }

// ---- objects by a name every PC understands: 0 none, 1-4 the teller's own players, 10 the chalice, the rest monsters
int64_t NameOf(uint32_t object) {
    if (!object) return 0;
    if (const int n = Ours(object); n >= 0) return OnePlayer() && n == 1 ? 9 : 1 + n;
    if (object == Mem::Read32(kChalice)) return 10;
    for (int i = 0; i < 64; ++i) if (Mem::Read32(kMonsters + uint32_t(i) * 4) == object) return MonsterName(i);
    return 11;                                  // something else: nobody can follow
}
uint32_t Named(int64_t name, const Friend& f) {
    if (name == 0 || name == 11) return 0;
    const std::string id = f.key.substr(0, f.key.rfind('/') + 1);
    if (name >= 1 && name <= 4) { const auto it = g_friends.find(id + std::to_string(name - 1)); return it != g_friends.end() && it->second->dressed ? Object(it->second->index) : 0; }
    if (name == 9) return OnePlayer() ? Player(1) : 0;
    if (name == 10) { const uint32_t o = Mem::Read32(kChalice); return Valid(o) ? o : 0; }
    const int slot = MonsterSlot(name);
    const uint32_t o = slot >= 0 ? Mem::Read32(kMonsters + uint32_t(slot) * 4) : 0;
    return Valid(o) && Valid(Mem::Read32(o + kModel)) ? o : 0;
}

// ---- telling
enum { kEffect = 1, kEnd = 2, kDelete = 3, kNoise = 4 };
void Add(const Json& row) { if (g_count < 200) { g_out.Add(row); ++g_count; } }
bool Tells() { return !g_quiet && !g_friends.empty(); }
bool Common(int bank) { return bank >= 1 && bank <= 7; }            // the same on every PC; the others belong to the monsters and maps
bool Cursor(uint32_t bank, uint32_t number) { return bank == 1 && number >= 0x47 && number <= 0x4E; }
uint32_t ByColour(uint32_t bank, uint32_t number, int seat) {       // four in a row, one for every player's colour
    if (bank == 1) for (const uint32_t first : {0x42u, 0x47u, 0x4Bu, 0x4Fu}) if (number >= first && number < first + 4) return first + uint32_t(seat);
    return number;
}
bool HasColour(uint32_t bank, uint32_t number) { return ByColour(bank, number, 0) != ByColour(bank, number, 1); }
int ColourOf(const Friend& f) { return f.colour >= 0 ? f.colour : f.seat >= 0 ? f.seat : f.index % 4; }
int ColourAt(int who) {
    if (who >= 4) { for (const auto& [key, f] : g_friends) if (f->index == who - 4) return ColourOf(*f); return (who - 4) % 4; }
    if (!g_coloured) return who;
    if (Player(uint32_t(who)) && !(who && OnePlayer())) return g_colour[who];
    for (const auto& [key, f] : g_friends) if (f->seat == who) return ColourOf(*f);
    return who;
}
uint32_t SourceOf() {                                               // the object behind SetParticleWorkParam
    const uint32_t id = Mem::Read16(kFx + 0x44 + 4);
    if (id) for (uint32_t i = 0; i < 4; ++i) if (const uint32_t p = Player(i); p && Mem::Read16(p + kId) == id) return p;
    return 0;
}
void TellEffect() {
    const uint32_t bank = Mem::Read32(kFxBank), number = Mem::Read32(kFxNumber), bind = Mem::Read32(kFx + 0x14), look = Mem::Read32(kFx + 0x18), source = SourceOf();
    const bool cursor = Cursor(bank, number) && Mem::Read32(kFx + 0x44) < 4;
    if (cursor ? Ours(Player(Mem::Read32(kFx + 0x44))) < 0 : Ours(bind) < 0 && Ours(look) < 0 && Ours(source) < 0 && !g_victim) return;
    if (!Common(int(bank))) { if (Logs()) RT_LOG(RT_TAG_OS) << "stand: not told: effect " << bank << "/" << number << std::endl; return; }
    Json row = Json::List();
    uint32_t has = 0;
    for (uint32_t i = 0; i < 4; ++i) if (Mem::Read32(kFx + i * 4)) has |= 1u << i;
    const uint32_t slot = Mem::Read32(kFx + 0x10);
    for (const int64_t v : {int64_t(kEffect), g_time, int64_t(bank << 8 | number), int64_t(slot), NameOf(bind), NameOf(look), cursor ? int64_t(1 + Mem::Read32(kFx + 0x44)) : NameOf(source), int64_t(Mem::Read32(kFx + 0x44)),
                            int64_t(int32_t(Mem::Read32(kFx + 0x1C))), int64_t(int32_t(Mem::Read32(kFx + 0x20))), Whole(GetF(kFx + 0x24)), Whole(GetF(kFx + 0x28)),
                            int64_t(int32_t(Mem::Read32(kFx + 0x30))), int64_t(Mem::Read8(kFx + 0x35)), int64_t(int32_t(Mem::Read32(kFx + 0x38))), int64_t(has)}) row.Add(v);
    const uint32_t from[] = {kFxAt, kFxTurn, kFxScale, kFxGoal};
    for (uint32_t i = 0; i < 4; ++i) if (has >> i & 1) for (uint32_t c = 0; c < 3; ++c) row.Add(Whole(GetF(from[i] + c * 4)));
    if (slot) g_lasting[slot] = row;
    if (!g_friends.empty()) Add(row);
}
bool Lasts(uint32_t slot) { for (uint32_t i = 0; i < kFxCount; ++i) if (const uint32_t m = kFxMade + i * kFxSize; Mem::Read32(m + 0x100) == slot && int32_t(Mem::Read32(m + 0x14)) != -0x1000) return true; return false; }

void TellAbout() {
    Json rows = Json::List();
    static std::string before;
    static int64_t toldAt = 0;
    std::string now;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        if (!p || (i && OnePlayer())) continue;
        const uint32_t work = Mem::Read32(p + kWorkOf);
        int64_t statuses = 0;
        for (uint32_t s = 0; s < uint32_t(kStatuses); ++s) if (Mem::Read16(work + kStatus + s * 2)) statuses |= 1ll << s;
        Json row = Json::List();
        const auto add = [&](int64_t v) { row.Add(v); now += std::to_string(v) + ","; };
        add(i); add(int32_t(Mem::Read32(p + kStateNow))); add(Mem::Read32(p + kSub)); add(statuses);
        for (const uint32_t at : {kWorkId, kTribe, kGender, kLook, kStrength, kStrength + 2, kStrength + 4, kCommandCount, kChosen}) add(Mem::Read16(work + at));
        add(Mem::Read16(p + kCommandMode) & 9); add(g_colour[i]);
        rows.Add(std::move(row));
    }
    if (now == before && g_time - toldAt < 75 && g_time >= toldAt) return;
    before = now; toldAt = g_time;
    Tell(Json().Set("a", g_area).Set("w", std::move(rows)));
}
// The names of what is in the command list: only the game can say what joined ones have become.
void TellCommands(CpuContext* ctx) {
    Json rows = Json::List();
    static std::string before;
    static int64_t toldAt = 0;
    std::string now;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        if (!p || (i && OnePlayer())) continue;
        const uint32_t work = Mem::Read32(p + kWorkOf);
        Json row = Json::List();
        row.Add(int64_t(i));
        for (uint32_t k = 2; k < 8 && k < Mem::Read16(work + kCommandCount); ++k) {
            const int item = int16_t(Mem::Read16(work + kCommands + k * 2)) < 0 ? 0 : int(Call(ctx, 0x8009F458, {work, k}));
            row.Add(int64_t(item)); now += std::to_string(item) + ",";
        }
        now += ";";
        rows.Add(std::move(row));
    }
    if (now == before && g_time - toldAt < 75 && g_time >= toldAt) return;
    before = now; toldAt = g_time;
    Tell(Json().Set("a", g_area).Set("c4", std::move(rows)));
}

// ---- hearing
void Forget(CpuContext* ctx, uint32_t object) {                      // whatever still hangs on this object
    constexpr uint32_t kLast = 0x7FFFFFF0u;
    bool any = false;
    for (uint32_t i = 0; i < kFxCount; ++i) {
        const uint32_t m = kFxMade + i * kFxSize;
        if (int32_t(Mem::Read32(m + 0x14)) == -0x1000 || (Mem::Read32(m + 0xD8) != object && Mem::Read32(m + 0xDC) != object)) continue;
        Mem::Write32(m + 0x100, kLast);
        any = true;
    }
    if (any) Call(ctx, 0x80058030, {0x80275EE8u, kLast, 0});         // CPartMng::pppDeleteSlot
}
void EndSlots(CpuContext* ctx, Friend& f) {
    Quiet quiet;
    for (const auto& [theirs, ours] : f.slots) Call(ctx, 0x8006A0E8, {kFlat, ours, 0});
    f.slots.clear(); f.running.clear();
}
void HearEffect(CpuContext* ctx, Friend& f, const std::vector<int64_t>& v) {
    if (v.size() < 16) return;
    const uint32_t bank = uint32_t(v[2] >> 8), has = uint32_t(v[15] & 15);
    uint32_t number = uint32_t(v[2] & 0xFF);
    size_t need = 16;
    for (uint32_t i = 0; i < 4; ++i) if (has >> i & 1) need += 3;
    if (v[2] < 0 || !Common(int(bank)) || v.size() < need) return;
    const uint32_t file = Mem::Read32(kFxBanks + bank * 0x38);
    if (!Valid(file) || number >= Mem::Read16(file + 4)) return;
    const bool again = v.size() > need;
    if (again && f.running.count(v[3])) return;
    const uint32_t bind = Named(v[4], f), look = Named(v[5], f);
    if ((v[4] && !bind) || (v[5] && !look)) return;
    uint32_t slot = 0;
    if (v[3]) { uint32_t& mine = f.slots[v[3]]; if (!mine) mine = Call(ctx, 0x8006A178, {kFlat}); slot = mine; f.running.insert(v[3]); }
    const bool cursor = Cursor(bank, number);
    int whose = f.index;                                            // several of them may play on that PC
    for (const uint32_t o : {cursor ? Named(v[6], f) : 0u, bind, look}) if (IsStand(o)) {
        whose = int((o - Object(0)) / 0x2000);
        break;
    }
    Call(ctx, 0x8006A350, {kFlat, bank << 8 | number, slot});
    Mem::Write32(kFx + 0x14, bind); Mem::Write32(kFx + 0x18, look);
    Mem::Write32(kFx + 0x1C, uint32_t(v[8])); Mem::Write32(kFx + 0x20, uint32_t(v[9]));
    PutF(kFx + 0x24, Part(v[10])); PutF(kFx + 0x28, Part(v[11]));
    if (v[12] > 0 && v[12] < 0x10000) Call(ctx, 0x8006A1A0, {kFlat, uint32_t(v[12]), uint32_t(v[13] & 0xFF), uint32_t(std::clamp<int64_t>(v[14], 0, 1000))});
    if (cursor) Mem::Write32(kFx + 0x44, uint32_t(kCursors + whose));
    else if (v[7] > 0 && v[7] < 0x500) {
        // The game looks for the caster by its number, and no list has the friend's: the chalice's keeps that quiet, and the
        // first of "do not hit these again" says who it really is.
        const uint32_t chalice = Mem::Read32(kChalice), source = Named(v[6], f);
        Mem::Write32(kFx + 0x44, uint32_t(v[7]));
        Mem::Write16(kFx + 0x48, Valid(chalice) ? Mem::Read16(chalice + kId) : Player(0) ? Mem::Read16(Player(0) + kId) : 0);
        Mem::Write8(kFx + 0x4A, 1);
        Mem::Write16(kFx + 0x4C, uint16_t(0x7E00 + (IsStand(source) ? (source - Object(0)) / 0x2000 : uint32_t(f.index))));
    }
    const uint32_t to[] = {kFxAt, kFxTurn, kFxScale, kFxGoal};
    size_t n = 16;
    for (uint32_t i = 0; i < 4; ++i) if (has >> i & 1) { for (uint32_t c = 0; c < 3; ++c) PutF(to[i] + c * 4, Part(v[n++])); Mem::Write32(kFx + i * 4, to[i]); }
    g_painting = whose;
    const int made = int32_t(Call(ctx, 0x8006A500, {kFlat}));
    g_painting = -1;
    if (Logs()) RT_LOG(RT_TAG_OS) << "stand: " << f.key << " effect " << std::hex << (bank << 8 | number) << std::dec << " item " << v[7] << (made < 0 ? " not made" : "") << std::endl;
}
void HearSound(CpuContext* ctx, Friend& f, const std::vector<int64_t>& v) {
    if (v.size() < 7 || v[3] <= 0 || v[3] >= 0xFFFF) return;
    const uint32_t from = Named(v[2], f), at = Scratch() + 0x5A00;
    const bool placed = v.size() >= 10;
    if (!from) return;
    if (placed) for (uint32_t c = 0; c < 3; ++c) PutF(at + c * 4, Part(v[7 + c]));
    Call(ctx, 0x80127650, {from, uint32_t(v[3]), uint32_t(std::clamp<int64_t>(v[4], 0, 1000)), uint32_t(std::clamp<int64_t>(v[5], 0, 1000)), uint32_t(std::clamp<int64_t>(v[6], -10000, 10000)), placed ? at : 0});
    if (Logs()) RT_LOG(RT_TAG_OS) << "stand: " << f.key << " sound " << v[3] << std::endl;
}
void Play(CpuContext* ctx, Friend& f) {
    Quiet quiet;
    while (!f.due.empty() && (double(f.due.front()[1]) <= f.clock + 0.5 || f.due.size() > 150)) {
        const std::vector<int64_t> v = std::move(f.due.front());
        f.due.pop_front();
        if (v[0] == kEffect) HearEffect(ctx, f, v);
        if (v[0] == kNoise) HearSound(ctx, f, v);
        if ((v[0] == kEnd || v[0] == kDelete) && v.size() >= 4) if (const auto it = f.slots.find(v[2]); it != f.slots.end()) {
            Call(ctx, v[0] == kEnd ? 0x8006A148 : 0x8006A0E8, {kFlat, it->second, v[3] ? 1u : 0u});
            f.running.erase(v[2]);
        }
    }
}

// ---- the object itself
void Make(Friend& f) {
    const uint32_t o = Object(f.index), work = WorkFor(f.index), me = Player(0);
    for (uint32_t i = 0; i < kPlayerSize; i += 4) Mem::Write32(o + i, Mem::Read32(me + i));
    for (uint32_t i = 0; i < kWorkSize; i += 4) Mem::Write32(work + i, Mem::Read32(Mem::Read32(me + kWorkOf) + i));
    Mem::Write32(o + kWorkOf, work); Mem::Write32(work + 0xC, o);
    Mem::Write16(o + kId, 0);
    Mem::Write8(o + kPad, 3);                                        // read by nothing: the friend's PC has done all that
    for (uint32_t i = 0; i < 3; ++i) { PutF(o + kFall + i * 4, 0); PutF(o + kShift + i * 4, 0); }
    for (uint32_t i = 0; i < 0x16; ++i) Mem::Write32(o + kSlots + i * 4, 0);
    for (uint32_t i = 0; i < 64; ++i) Mem::Write16(work + kBag + i * 2, 0xFFFF);
    for (uint32_t i = 0; i < 8; ++i) { Mem::Write16(work + kCommands + i * 2, 0xFFFF); Mem::Write16(work + kJoined + i * 2, 0); }
    Mem::Write16(work + kCommandCount, 2); Mem::Write16(work + kChosen, 0);
    Mem::Write32(o + kSword, 0xFFFFFFFFu); Mem::Write32(o + kLinks, 0); Mem::Write32(o + kCarries, 0);
    f.fresh = false;
}
void Update(Friend& f, const FriendBody& b) {
    const uint32_t o = Object(f.index), work = WorkFor(f.index), me = Player(0);
    const Actor& a = b.now;
    if (f.fresh) Make(f);
    f.clock = b.clock; f.dressed = b.body != 0;
    for (const uint32_t at : {kAt, kWas}) { PutF(o + at, a.x); PutF(o + at + 4, a.y); PutF(o + at + 8, a.z); }
    PutF(o + kTurnAt, a.turn); PutF(o + kTurnGoal, a.turn);
    Mem::Write32(o + kModel, b.body); Mem::Write32(o + kModel + 4, b.weapon); Mem::Write32(o + kModel + 8, b.shield);
    Mem::Write32(o + kNodeBits, Mem::Read32(me + kNodeBits));       // in play or in a scene: as ours
    Mem::Write32(o + kShownBits, Mem::Read32(me + kShownBits));
    Mem::Write32(o + kStateFrame, Mem::Read32(o + kStateFrame) + 1);
    const int state = f.aiming ? f.aim.state : f.state, sub = f.aiming ? 1 : f.sub;
    if (int32_t(Mem::Read32(o + kStateNow)) != state) Mem::Write32(o + kStateFrame, 0);
    Mem::Write32(o + kStateNow, uint32_t(state)); Mem::Write32(o + kSub, uint32_t(sub));
    Mem::Write32(o + kCharged, f.aiming ? uint32_t(f.aim.charged) : 0); Mem::Write32(o + kReleased, f.aiming ? uint32_t(f.aim.released) : 0);
    if (f.aiming) {
        Mem::Write32(o + kSpell, uint32_t(f.aim.item));
        for (const uint32_t at : {o + kAimAt, o + kAimGoal, work + kCursorAt}) { PutF(at, f.aim.x); PutF(at + 4, f.aim.y); PutF(at + 8, f.aim.z); }
    }
    Mem::Write16(work + kHp, uint16_t(a.hp)); Mem::Write16(work + kMaxHp, uint16_t(std::clamp(a.maxHp, 0, 16)));
    for (uint32_t s = 0; s < uint32_t(kStatuses); ++s) Mem::Write16(work + kStatus + s * 2, f.statuses >> s & 1 ? 25 : 0);
    Mem::Write32(work + kSeatOf, uint32_t(std::max(0, f.seat)));
    PutString(work + kName, a.name, 16);
    const std::vector<int64_t>& w = f.about;
    if (w.size() < 13) return;
    Mem::Write16(work + kWorkId, uint16_t(w[4])); Mem::Write16(work + kTribe, uint16_t(w[5] & 3)); Mem::Write16(work + kGender, uint16_t(w[6] & 1)); Mem::Write16(work + kLook, uint16_t(w[7] & 3));
    for (uint32_t i = 0; i < 3; ++i) Mem::Write16(work + kStrength + i * 2, uint16_t(std::clamp<int64_t>(w[8 + i], 0, 999)));
    const int count = int(std::clamp<int64_t>(w[11], 2, 8));
    Mem::Write16(work + kCommandCount, uint16_t(count)); Mem::Write16(work + kChosen, uint16_t(std::clamp<int64_t>(w[12], 0, count - 1)));
    if (w.size() > 13) Mem::Write16(o + kCommandMode, uint16_t(w[13] & 9));
}

// Who keeps a colour that two players have goes by name, which is the same on every PC. The other one takes one that is free
// or, with more than four players, one that fewer have. Every PC decides for its own players only and says what it chose.
void ChooseColours(const Scene& around) {
    static std::string caravan;
    static int since[4] = {};
    if (caravan != around.caravan) { caravan = around.caravan; for (int i = 0; i < 4; ++i) g_colour[i] = i; }
    for (int i = 0; i < 4; ++i) {
        if (!Player(uint32_t(i)) || (i && OnePlayer())) { since[i] = 0; continue; }
        int count[4] = {}, before = 0, after = 0;
        const std::string me = around.me + "/" + std::to_string(i);
        const auto meet = [&](int colour, const std::string& other) { ++count[colour]; if (colour == g_colour[i]) ++(other < me ? before : after); };
        for (int k = 0; k < 4; ++k) if (k != i && Player(uint32_t(k)) && !(k && OnePlayer())) meet(g_colour[k], around.me + "/" + std::to_string(k));
        for (const auto& [key, f] : g_friends) if (f->colour >= 0) meet(f->colour, key);
        const int best = int(std::min_element(count, count + 4) - count);
        if (!before || after || count[best] >= count[g_colour[i]]) { since[i] = 0; continue; }
        if (++since[i] < 10) continue;                               // the other one may be moving already
        since[i] = 0;
        RT_LOG(RT_TAG_OS) << "online: player " << i + 1 << " changes from colour " << g_colour[i] << " to " << best << std::endl;
        g_colour[i] = best;
    }
}
// What lies on the ground in somebody's old colour is made again in the new one.
void Repaint(CpuContext* ctx) {
    for (auto it = g_rings.begin(); it != g_rings.end();) {
        const uint32_t slot = it->first;
        const Ring ring = it->second;
        if (ColourAt(ring.who) == ring.colour) { ++it; continue; }
        it = g_rings.erase(it);
        if (!Lasts(slot)) continue;
        ctx->gpr[3] = kFlat; ctx->gpr[4] = slot; ctx->gpr[5] = 0;
        func_8006A0E8(ctx);                                          // not told: it is the same effect
        for (uint32_t i = 0; i < ring.made.size(); ++i) Mem::Write32(kFx + i * 4, ring.made[i]);
        Mem::Write32(kFxNumber, ByColour(1, ring.number, ColourAt(ring.who)));
        ctx->gpr[3] = kFlat;
        func_8006A500(ctx);
        it = g_rings.insert_or_assign(slot, Ring{ring.made, ring.number, ring.who, ColourAt(ring.who)}).first;
        ++it;
        if (Logs()) RT_LOG(RT_TAG_OS) << "stand: slot " << slot << " of " << ring.who << " now in colour " << ColourAt(ring.who) << std::endl;
    }
    if (g_time % 100 == 0) for (auto it = g_rings.begin(); it != g_rings.end();) if (Lasts(it->first)) ++it; else it = g_rings.erase(it);
}

// Four places, as in the game: ours keep theirs, friends take the others in the order they come. When there are more friends
// than places, those the enemies are busy with keep theirs, and the rest goes to whoever is closest to one.
bool Free(int seat) { return seat > 0 && (OnePlayer() || !Player(uint32_t(seat))); }
float ToMonster(const Friend& f) {
    const uint32_t o = Object(f.index);
    float best = 1e9f;
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t m = Mem::Read32(kMonsters + i * 4);
        if (!Valid(m) || !Valid(Mem::Read32(m + kWorkOf)) || Mem::Read16(Mem::Read32(m + kWorkOf) + kHp) == 0) continue;
        if (f.seat >= 0 && int32_t(Mem::Read32(m + 0x6C4)) == f.seat) return 0;
        best = std::min(best, std::hypot(GetF(m + kAt) - GetF(o + kAt), GetF(m + kAt + 8) - GetF(o + kAt + 8)));
    }
    return best;
}
void Leave(Friend& f) {
    for (uint32_t i = 0; i < 64; ++i) if (const uint32_t m = Mem::Read32(kMonsters + i * 4); Valid(m) && int32_t(Mem::Read32(m + 0x6C4)) == f.seat) Mem::Write32(m + 0x6C4, 0xFFFFFFFFu);
    f.seat = -1;
}
void Seat() {
    std::vector<Friend*> waiting;
    std::set<int> taken;
    for (auto& [key, f] : g_friends) {
        if (f->seat >= 0 && !Free(f->seat)) Leave(*f);
        if (f->seat >= 0) taken.insert(f->seat); else waiting.push_back(f.get());
    }
    for (Friend* f : waiting) for (int s = 1; s < 4 && f->seat < 0; ++s) if (Free(s) && taken.insert(s).second) f->seat = s;
    if (g_time % 25 || waiting.empty()) return;
    Friend *distant = nullptr, *close = nullptr;
    float farthest = 0, nearest = 1e9f;
    for (auto& [key, f] : g_friends) {
        const float d = ToMonster(*f);
        if (f->seat >= 0 && d > farthest) { distant = f.get(); farthest = d; }
        if (f->seat < 0 && d < nearest) { close = f.get(); nearest = d; }
    }
    if (distant && close && nearest < farthest * 0.6f) { const int s = distant->seat; Leave(*distant); close->seat = s; }
}

} // namespace StandCode

StandCorner::StandCorner(uint32_t i) : m_seat(i), m_on(i > 0 && i < 4 && StandAt(int(i)) != 0) {
    using namespace StandCode;
    if (!m_on) return;
    m_object = Mem::Read32(kParty + i * 4); m_work = Mem::Read32(kWorks + i * 4); m_onePlayer = Mem::Read8(kOnePlayer);
    Mem::Write32(kParty + i * 4, StandAt(int(i))); Mem::Write32(kWorks + i * 4, StandAt(int(i)) + 0x1000); Mem::Write8(kOnePlayer, 0);
}
StandCorner::~StandCorner() {
    using namespace StandCode;
    if (m_on) { Mem::Write32(kParty + m_seat * 4, m_object); Mem::Write32(kWorks + m_seat * 4, m_work); Mem::Write8(kOnePlayer, m_onePlayer); }
}
Quiet::Quiet() { ++StandCode::g_quiet; }
Quiet::~Quiet() { --StandCode::g_quiet; }
OnlyOurs::OnlyOurs() { ++StandCode::g_onlyOurs; }
OnlyOurs::~OnlyOurs() { --StandCode::g_onlyOurs; }

Everybody::Everybody() : m_on(!StandCode::g_friends.empty()) {
    using namespace StandCode;
    m_onePlayer = Mem::Read8(kOnePlayer);
    for (uint32_t i = 0; i < 4; ++i) { m_objects[i] = Mem::Read32(kParty + i * 4); m_works[i] = Mem::Read32(kWorks + i * 4); }
    if (!m_on) return;
    for (uint32_t i = 1; i < 4; ++i) {
        const uint32_t o = StandAt(int(i));
        if (o) { Mem::Write32(kParty + i * 4, o); Mem::Write32(kWorks + i * 4, o + 0x1000); }
        else if (m_onePlayer) Mem::Write32(kParty + i * 4, 0);        // the moogle: no enemy minds him, but only while one plays
    }
    Mem::Write8(kOnePlayer, 0);
}
Everybody::~Everybody() {
    using namespace StandCode;
    if (!m_on) return;
    for (uint32_t i = 1; i < 4; ++i) { Mem::Write32(kParty + i * 4, m_objects[i]); Mem::Write32(kWorks + i * 4, m_works[i]); }
    Mem::Write8(kOnePlayer, m_onePlayer);
}

uint32_t Stand(const std::string& key) { using namespace StandCode; const auto it = g_friends.find(key); return it != g_friends.end() && !it->second->fresh ? Object(it->second->index) : 0; }
uint32_t StandAt(int seat) { using namespace StandCode; for (const auto& [key, f] : g_friends) if (f->seat == seat && !f->fresh) return Object(f->index); return 0; }
int CornerOf(const std::string& id) { using namespace StandCode; for (const auto& [key, f] : g_friends) if (key.rfind(id + "/", 0) == 0 && f->seat >= 0) return f->seat; return -1; }
void StandAim(const std::string& key, const FriendAim* aim) {
    using namespace StandCode;
    const auto it = g_friends.find(key);
    if (it == g_friends.end()) return;
    it->second->aiming = aim != nullptr;
    if (aim) it->second->aim = *aim;
}

void StandsHear(CpuContext* ctx, const Told& told) {
    using namespace StandCode;
    const Json& m = *told.what;
    const auto find = [&](int64_t slot) -> Friend* { const auto it = g_friends.find(told.from + "/" + std::to_string(slot)); return it == g_friends.end() ? nullptr : it->second.get(); };
    const auto numbers = [](const Json& row) { std::vector<int64_t> v; for (const Json& j : row.Items()) { if (v.size() >= 32) break; v.push_back(j.Int()); } return v; };
    for (const Json& row : m["w"].Items()) {
        const std::vector<int64_t> v = numbers(row);
        Friend* f = v.size() >= 13 ? find(v[0]) : nullptr;
        if (!f) continue;
        if (v.size() > 14) f->colour = int(v[14] & 3);
        f->about = v; f->state = int(std::clamp<int64_t>(v[1], -100, 100)); f->sub = int(std::clamp<int64_t>(v[2], 0, 100)); f->statuses = v[3];
    }
    for (const Json& row : m["c4"].Items()) {
        const std::vector<int64_t> v = numbers(row);
        Friend* f = v.empty() ? nullptr : find(v[0]);
        if (!f || f->fresh) continue;
        const uint32_t work = WorkFor(f->index);
        for (uint32_t k = 2; k < 8; ++k) {
            const int64_t item = k - 1 < v.size() ? v[k - 1] : 0;
            const bool is = item > 0 && item < 0x500;
            Mem::Write16(work + kBag + k * 2, is ? uint16_t(item) : 0xFFFF); Mem::Write16(work + kCommands + k * 2, is ? uint16_t(k) : 0xFFFF);
        }
    }
    if (m["f"].Items().empty()) return;
    // One of theirs keeps the order for all of them.
    Friend* first = nullptr;
    for (auto& [key, f] : g_friends) if (!first && key.rfind(told.from + "/", 0) == 0) first = f.get();
    if (first) for (const Json& row : m["f"].Items()) if (std::vector<int64_t> v = numbers(row); v.size() >= 4 && first->due.size() < 400) first->due.push_back(std::move(v));
}

void StandsFrame(CpuContext* ctx, const Scene& around, const std::string& area, int64_t time, const std::vector<FriendBody>& friends) {
    using namespace StandCode;
    g_time = time;
    g_area = area;
    if (!Player(0)) return;
    g_coloured = true;
    for (auto it = g_friends.begin(); it != g_friends.end();) {
        if (std::any_of(friends.begin(), friends.end(), [&](const FriendBody& b) { return b.key == it->first; })) { ++it; continue; }
        Leave(*it->second);
        EndSlots(ctx, *it->second);
        Forget(ctx, Object(it->second->index));
        it = g_friends.erase(it);
    }
    bool more = false;
    for (const FriendBody& b : friends) {
        std::unique_ptr<Friend>& f = g_friends[b.key];
        if (!f) {
            std::set<int> used;
            for (const auto& [key, other] : g_friends) if (other) used.insert(other->index);
            int index = 0;
            while (used.count(index)) ++index;
            if (index >= kMost) { g_friends.erase(b.key); continue; }
            f = std::make_unique<Friend>(); f->key = b.key; f->index = index;
            more = true;
        }
        Update(*f, b);
    }
    Seat();
    if (around.area == area) ChooseColours(around);
    Repaint(ctx);
    for (auto& [key, f] : g_friends) Play(ctx, *f);
    if (g_friends.empty()) { g_out = Json::List(); g_count = 0; return; }
    // Again now and then: when it was told first, this player was perhaps not there yet on the other PC.
    if (more || g_time % 75 == 0) for (const auto& [slot, row] : g_lasting) if (Lasts(slot)) { Json again = row; again.Add(1); Add(again); }
    TellAbout();
    TellCommands(ctx);
    if (g_count) Tell(Json().Set("a", area).Set("f", std::exchange(g_out, Json::List())));
    g_count = 0;
}
void StandUndressed(CpuContext* ctx, const std::string& key) {
    using namespace StandCode;
    const auto it = g_friends.find(key);
    if (it == g_friends.end()) return;
    Forget(ctx, Object(it->second->index));
    ShareLetGo(ctx, Object(it->second->index));
    Mem::Write32(Object(it->second->index) + kModel, 0);
    it->second->dressed = false;
}
void StandsGone(CpuContext* ctx) {
    using namespace StandCode;
    for (auto& [key, f] : g_friends) { Leave(*f); EndSlots(ctx, *f); Forget(ctx, Object(f->index)); ShareLetGo(ctx, Object(f->index)); }
    g_rings.clear(); g_coloured = g_coloured && CaravanPlayers() > 0;        // our own colour stays while the friends are out of sight
    g_friends.clear(); g_lasting.clear(); g_out = Json::List(); g_count = 0;
}

// The four corners' frames are one drawing in four colours, on one picture, those on the right the other way round.
void PaintCorner(CpuContext* ctx) {
    using namespace StandCode;
    if (g_frame < 0 || ctx->fpr[3].d != 128 || ctx->fpr[4].d != 56) return;
    const uint32_t place = (ctx->fpr[5].d != 0 ? 2u : 0u) | (ctx->fpr[6].d != 0 ? 1u : 0u), colour = uint32_t(g_frame);
    ctx->fpr[5].d = colour & 2 ? 128 : 0; ctx->fpr[6].d = colour & 1 ? 56 : 0;
    if ((place ^ colour) & 1) ctx->gpr[4] ^= 8;
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_fxput_8006a500(CpuContext* ctx) {
    using namespace StandCode;
    if (g_onlyOurs && IsStand(Mem::Read32(kFx + 0x14))) { ctx->gpr[3] = 0xFFFFFFFFu; return; }
    if (!g_quiet) TellEffect();
    const uint32_t bank = Mem::Read32(kFxBank), number = Mem::Read32(kFxNumber), slot = Mem::Read32(kFx + 0x10);
    if (!g_coloured || !HasColour(bank, number)) { func_8006A500(ctx); return; }
    int place = 0;
    while (ByColour(bank, number, place) != number) ++place;
    const int who = g_painting >= 0 ? 4 + g_painting : place, colour = ColourAt(who);
    if (slot) { Ring& ring = g_rings[slot]; for (uint32_t i = 0; i < ring.made.size(); ++i) ring.made[i] = Mem::Read32(kFx + i * 4); ring.number = number; ring.who = who; ring.colour = colour; }
    Mem::Write32(kFxNumber, ByColour(bank, number, colour));
    func_8006A500(ctx);
    Mem::Write32(kFxNumber, number);
}
REGISTER_NATIVE_FUNCTION_AS(0x8006A500, online_fxput_8006a500, "online_fxput_8006a500");

static void TellSlot(int what, uint32_t slot, uint32_t force) {
    using namespace StandCode;
    const auto it = g_lasting.find(slot);
    if (!slot || it == g_lasting.end()) return;
    g_lasting.erase(it);
    if (!Tells()) return;
    Json row = Json::List();
    for (const int64_t v : {int64_t(what), g_time, int64_t(slot), int64_t(force != 0)}) row.Add(v);
    Add(row);
}
extern "C" void online_fxend_8006a148(CpuContext* ctx) { TellSlot(StandCode::kEnd, ctx->gpr[4], ctx->gpr[5]); func_8006A148(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8006A148, online_fxend_8006a148, "online_fxend_8006a148");
extern "C" void online_fxdelete_8006a0e8(CpuContext* ctx) { TellSlot(StandCode::kDelete, ctx->gpr[4], ctx->gpr[5]); func_8006A0E8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8006A0E8, online_fxdelete_8006a0e8, "online_fxdelete_8006a0e8");

extern "C" void online_sound_80127650(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t who = ctx->gpr[3], sound = ctx->gpr[4], at = ctx->gpr[8];
    if (Tells() && sound && sound != 0xFFFF && (Ours(who) >= 0 || g_victim)) {
        Json row = Json::List();
        for (const int64_t v : {int64_t(kNoise), g_time, NameOf(who), int64_t(sound), int64_t(int32_t(ctx->gpr[5])), int64_t(int32_t(ctx->gpr[6])), int64_t(int32_t(ctx->gpr[7]))}) row.Add(v);
        if (at) for (uint32_t c = 0; c < 3; ++c) row.Add(Whole(GetF(at + c * 4)));
        Add(row);
    }
    func_80127650(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80127650, online_sound_80127650, "online_sound_80127650");

extern "C" void online_hit_80111508(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t param = ctx->gpr[9], before = g_source;
    const uint32_t mark = Valid(param) && Mem::Read8(param + 6) ? Mem::Read16(param + 8) - 0x7E00u : 0xFFFFu;
    g_source = mark < uint32_t(kMost) ? Object(int(mark)) : 0;
    func_80111508(ctx);
    g_source = before;
}
REGISTER_NATIVE_FUNCTION_AS(0x80111508, online_hit_80111508, "online_hit_80111508");

extern "C" void online_damage_8010d700(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t victim = ctx->gpr[3];
    if (g_source) {
        if (Ours(victim) < 0) return;            // a friend's spell on a monster counts on the friend's PC
        if (Logs()) RT_LOG(RT_TAG_OS) << "stand: a friend's spell " << ctx->gpr[5] << " reaches player " << Ours(victim) << std::endl;
        ctx->gpr[4] = g_source;
    }
    const bool told = Ours(victim) >= 0 || Ours(ctx->gpr[4]) >= 0;
    if (told) ++g_victim;
    func_8010D700(ctx);
    if (told) --g_victim;
}
REGISTER_NATIVE_FUNCTION_AS(0x8010D700, online_damage_8010d700, "online_damage_8010d700");

extern "C" void online_cursor_800143a4(CpuContext* ctx) {
    using namespace StandCode;
    const int which = int(ctx->gpr[4]) - kCursors;
    if (which < 0 || which >= kMost) { func_800143A4(ctx); return; }
    for (uint32_t i = 0; i < 3; ++i) { PutF(ctx->gpr[5] + i * 4, GetF(WorkFor(which) + kCursorAt + i * 4)); PutF(ctx->gpr[6] + i * 4, i == 1 ? 1.0f : 0.0f); }
}
REGISTER_NATIVE_FUNCTION_AS(0x800143A4, online_cursor_800143a4, "online_cursor_800143a4");

extern "C" void online_panel_8009bedc(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t place = Mem::Read32(ctx->gpr[3] + 0x18);
    const int colour = place < 4 ? ColourAt(int(place)) : -1;
    StandCorner corner(place);
    g_frame = colour;
    const bool brush = place == 0 && (Mem::Read8(0x80299F60u + 0x12E4) & 2) != 0;      // painting the moogle: a pointer that goes everywhere
    const bool says = Mem::Read32(ctx->gpr[3] + 8) != 0;        // a window with text, not only the corner of a player
    if (says) FfccOnlineNamesBelow(ctx);
    if (says && place > 3) ShareDark(ctx, true);
    FfccWide::Side side(place > 3 || brush ? 0 : place & 1 ? 1 : -1);
    func_8009BEDC(ctx);
    g_frame = -1;
}
REGISTER_NATIVE_FUNCTION_AS(0x8009BEDC, online_panel_8009bedc, "online_panel_8009bedc");
extern "C" void online_command_800a39c4(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t ring = ctx->gpr[3], seat = Mem::Read32(ring + 8);
    if (seat > 0 && seat < 4 && StandAt(int(seat))) for (const uint32_t button : {0u, 1u}) {      // what a button does now: only for whoever holds that controller
        Mem::Write32(ring + 0x20 + button * 8, 0xFFFFFFFFu);
        Mem::Write32(ring + 0x40 + button * 12, 0);
    }
    StandCorner corner(seat);
    FfccWide::Side side(seat & 1 ? 1 : -1);
    func_800A39C4(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800A39C4, online_command_800a39c4, "online_command_800a39c4");
extern "C" void online_commandcalc_800a4c3c(CpuContext* ctx) { StandCorner corner(StandCode::Mem::Read32(ctx->gpr[3] + 8)); func_800A4C3C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800A4C3C, online_commandcalc_800a4c3c, "online_commandcalc_800a4c3c");
extern "C" void online_arrow_800a2dd4(CpuContext* ctx) {
    using namespace StandCode;
    const uint32_t place = Mem::Read32(ctx->gpr[3] + 8);
    const int colour = place < 4 ? ColourAt(int(place)) : -1;
    StandCorner corner(place);
    const uint32_t work = colour >= 0 ? Mem::Read32(kWorks + place * 4) : 0;
    if (!work) { func_800A2DD4(ctx); return; }
    const uint32_t before = Mem::Read32(work + kSeatOf);            // read here for the arrow's colour only
    Mem::Write32(work + kSeatOf, uint32_t(colour));
    func_800A2DD4(ctx);
    Mem::Write32(work + kSeatOf, before);
}
REGISTER_NATIVE_FUNCTION_AS(0x800A2DD4, online_arrow_800a2dd4, "online_arrow_800a2dd4");

#endif // RECOMP_PROJECT_FFCC
