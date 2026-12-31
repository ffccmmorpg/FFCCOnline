#include "online_bot.h"

#include "online_draw.h"
#include "online_client.h"
#include "online_map.h"
#include "online_menu.h"
#include "online_options.h"
#include "online_people.h"
#include "online_prizes.h"
#include "online_scale.h"
#include "online_share.h"
#include "online_stand.h"
#include "../ffcc_menus.h"
#include "../ffcc_rate.h"

#include "abi_bridge.h"
#include "guest_clock.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <tuple>

#if defined(RECOMP_PROJECT_FFCC)

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

bool FfccOnlineTravelling();                      // online_hooks.cpp

namespace BotMemory {
// The shared memory. Each part has a number that is odd while it is being written.
struct Text { std::atomic<uint32_t> turn; uint32_t size; };
constexpr uint32_t kSeen = 0, kPads = 0x20000, kGround = 0x21000, kBook = 0x140000, kAll = 0x180000;
uint8_t* Shared() {
    static uint8_t* const at = [] () -> uint8_t* {
#if defined(_WIN32)
        const char* const name = std::getenv("WIICOMPILED_BOT");
        if (!name || !*name) return nullptr;
        const HANDLE file = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kAll, ("Local\\ffcc-bot-" + std::string(name)).c_str());
        return file ? static_cast<uint8_t*>(MapViewOfFile(file, FILE_MAP_ALL_ACCESS, 0, 0, kAll)) : nullptr;
#else
        return nullptr;
#endif
    }();
    return at;
}
void Write(uint32_t part, uint32_t room, const std::string& text) {
    if (text.size() + sizeof(Text) > room) return;
    Text* const t = reinterpret_cast<Text*>(Shared() + part);
    const uint32_t turn = t->turn.load() | 1;
    t->turn.store(turn);
    t->size = uint32_t(text.size());
    std::memcpy(Shared() + part + sizeof(Text), text.data(), text.size());
    t->turn.store(turn + 1);
}
} // namespace BotMemory

// Per controller 8 bytes: in use, x, y, 0, buttons (32 bit, written in one go together with the rest by the other side).
bool FfccBotPad(int port, uint16_t& buttons, int8_t& x, int8_t& y) {
    using namespace BotMemory;
    if (!Shared() || port < 0 || port > 3) return false;
    const uint64_t v = reinterpret_cast<std::atomic<uint64_t>*>(Shared() + kPads)[port].load();
    if (!(v & 1)) return false;
    x = int8_t(v >> 8); y = int8_t(v >> 16); buttons = uint16_t(v >> 32);
    return true;
}

namespace FfccOnline {
namespace BotCode {

using Mem = ::Memory;
using namespace BotMemory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc; the same as in online_share.cpp.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kMonsters = kGameAt + 0xC5D0, kChalice = kGameAt + 0xC7D0, kCircle = kGameAt + 0xCA10;
constexpr uint32_t kFlat = 0x80299F60u, kFirst = kFlat + 0x8CC, kItems = 0x802BDD80u, kItemsEnd = kItems + 0xAF80, kMenuPcs = 0x802EA1C0u, kMoogle = 0x803001D8u;
constexpr uint32_t kNext = 0x24, kVars = 0x10, kClass = 0x14, kFlags = 0x38, kWorkOf = 0x58, kOnScreen = 0x60, kAt = 0x15C, kTurnAt = 0x1A8, kSolid = 0x1C4;
constexpr uint32_t kKind = 0x500, kNumber = 0x504, kStateNow = 0x520, kStateFrame = 0x528, kSub = 0x52C, kSpell = 0x560;
constexpr uint32_t kReleased = 0x660, kCharged = 0x668, kAimAt = 0x66C, kMiasma = 0x688, kTarget = 0x6E4, kSecond = 0x6E8, kCarries = 0x6F0, kCommandMode = 0x6F4;
constexpr uint32_t kItemTable = 0xC5A8, kCreatures = 0xC5A4, kRecipes = 0xC7D8, kRecipeCount = 0xC7D4, kItemNames = 0xE17C, kRow = 0x48;
constexpr int kLockKind = 26, kChestKind = 0xCC;

int g_now = 0;

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
uint32_t Player(uint32_t i) { const uint32_t o = Mem::Read32(kParty + i * 4); return Valid(o) && Valid(Mem::Read32(o + kWorkOf)) ? o : 0; }
uint32_t Var(uint32_t o, int n) { return Mem::Read32(o + kVars) + uint32_t(n) * 4; }
bool Alive(uint32_t o) { return int16_t(Mem::Read16(o + kClass)) >= 0 && (Mem::Read8(o + kFlags) & 0xC0) == 0 && Valid(Mem::Read32(o + kVars)); }
bool IsItem(uint32_t o) { return o >= kItems && o < kItemsEnd; }
bool IsThing(uint32_t o) { return o >= 0x802AC040u && o < 0x802CA8E0u + 0x1D000; }
int Kind(uint32_t o) { return int(Mem::Read32(o + kKind)); }
uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}

// ---- JSON, written by hand: this is made up to two hundred times a second
struct Out {
    std::string s;
    bool first = true;
    void Comma() { if (!first) s += ','; first = false; }
    void Name(const char* k) { Comma(); s += '"'; s += k; s += "\":"; }
    static std::string Quote(const std::string& t) { std::string o = "\""; for (const char c : t) if (c == '"' || c == '\\') { o += '\\'; o += c; } else if (uint8_t(c) >= 32 && uint8_t(c) < 127) o += c; else o += ' '; return o + '"'; }
    static std::string Num(double v) { if (!std::isfinite(v)) return "0"; char b[32]; std::snprintf(b, sizeof b, "%.2f", v); return b; }
    Out& Int(const char* k, int64_t v) { Name(k); s += std::to_string(v); return *this; }
    Out& Real(const char* k, double v) { Name(k); s += Num(v); return *this; }
    Out& Str(const char* k, const std::string& v) { Name(k); s += Quote(v); return *this; }
    Out& Raw(const char* k, const std::string& v) { Name(k); s += v; return *this; }
    Out& Spot(const char* k, uint32_t at) { Name(k); s += '[' + Num(GetF(at)) + ',' + Num(GetF(at + 4)) + ',' + Num(GetF(at + 8)) + ']'; return *this; }
    std::string Done() const { return '{' + s + '}'; }
};
struct Rows { std::string s; void Add(const std::string& v) { if (!s.empty()) s += ','; s += v; } std::string Done() const { return '[' + s + ']'; } };

std::string TextAt(uint32_t at, size_t limit) {
    std::string out;
    for (uint32_t i = 0; Valid(at) && i < limit; ++i) { const char c = char(Mem::Read8(at + i)); if (!c) break; out += c; }
    return out;
}
std::string ItemName(int item) {
#if FFCC_JAPAN
    constexpr int kForms = 1, kForm = 0;
#else
    constexpr int kForms = 5, kForm = 4;
#endif
    const uint32_t names = Mem::Read32(kGameAt + kItemNames);
    return Valid(names) && item > 0 ? TextAt(Mem::Read32(names + uint32_t(item * kForms + kForm) * 4), 40) : "";
}

std::string MonsterName(int kind) {
#if FFCC_JAPAN
    const uint32_t at = uint32_t(kind) * 4;
#else
    const uint32_t at = uint32_t(kind * 5 + 1) * 4;
#endif
    const uint32_t names = Mem::Read32(kGameAt + kItemNames + 12);
    return Valid(names) ? TextAt(Mem::Read32(names + at), 40) : "";
}

// What a player knows about spells and items from playing: names, kinds and which spells go together.
void Book() {
    static bool done = false;
    const uint32_t table = Mem::Read32(kGameAt + kItemTable), recipes = Mem::Read32(kGameAt + kRecipes), count = Mem::Read32(kGameAt + kRecipeCount);
    if (done || !Valid(table) || !Valid(recipes) || !Valid(Mem::Read32(kGameAt + kItemNames))) return;
    done = true;
    Rows items, spells;
    for (int i = 1; i < 0x240; ++i) {
        const uint32_t row = table + uint32_t(i) * kRow;
        items.Add('[' + std::to_string(i) + ',' + std::to_string(Mem::Read16(row)) + ',' + std::to_string(Mem::Read16(row + 0xA)) + ',' + std::to_string(Mem::Read16(row + 8)) + ',' +
                  std::to_string(Mem::Read16(row + 0x30)) + ',' + Out::Quote(ItemName(i)) + ',' + std::to_string(Mem::Read16(row + 6)) + ',' +
                  std::to_string(Mem::Read16(row + 0x20)) + ',' + std::to_string(Mem::Read16(row + 0x24)) + ',' + [&] {      // price, making, materials, how many, results
                      std::string s;
                      for (const uint32_t at : {0x26, 0x28, 0x2A, 0x2C, 0x2E, 0x30, 0x38, 0x3A, 0x3C, 0x3E}) s += (s.empty() ? "" : ",") + std::to_string(int16_t(Mem::Read16(row + at)));
                      return s;
                  }() + ']');
    }
    for (uint32_t i = 0; i < count && i < 400; ++i) {
        std::string row;
        for (uint32_t k = 0; k < 13; ++k) row += (k ? "," : "") + std::to_string(Mem::Read16(recipes + i * 26 + k * 2));
        spells.Add('[' + row + ']');
    }
    // The creatures: what kind of thing each is, how it moves, what it can stand, and for each of its attacks from and to
    // which distance and how often. The same table the game's own thinking uses.
    Rows foes;
    const uint32_t creatures = Mem::Read32(kGameAt + kCreatures);
    for (uint32_t i = 0; i < 198 && Valid(creatures); ++i) {
        const uint32_t at = creatures + i * 464, data = at + 16;
        if (Mem::Read16(data + 0xCC) == 0xFFFF) continue;
        Rows stands, does;
        for (uint32_t k = 0; k < 11; ++k) stands.Add(std::to_string(Mem::Read16(data + 0xDE + k * 2)));
        for (uint32_t k = 0; k < 8; ++k) if (const uint32_t a = data + 0x110 + k * 16; Mem::Read16(a) != 0xFFFF) does.Add('[' + std::to_string(Mem::Read16(a + 2)) + ',' + std::to_string(Mem::Read16(a + 4)) + ',' + std::to_string(Mem::Read16(a + 6)) + ']');
        foes.Add(Out().Int("kind", i).Str("name", MonsterName(int(i))).Int("flags", Mem::Read16(data + 0xFE)).Int("view", Mem::Read16(data + 0xCA)).Int("far", Mem::Read16(data + 0xCC))
                     .Int("speed", Mem::Read16(data + 0xD4)).Int("full", Mem::Read16(at + 6)).Int("might", Mem::Read16(at + 8)).Int("guard", Mem::Read16(at + 12)).Raw("stands", stands.Done()).Raw("does", does.Done()).Done());
    }
    Write(kBook, kAll - kBook, Out().Raw("items", items.Done()).Raw("joint", spells.Done()).Raw("foes", foes.Done()).Done());
}

// ---- the ground our first player could walk to: squares of 8, each with its height and the ways out of it. As a player
// sees it on the screen, but worked out a little in every frame, so that the game never stops for it.
bool Bump(CpuContext* ctx, const float* at, float dx, float dy, float dz, float radius, uint32_t mask) {
    const uint32_t v = Scratch() + 0x5700, values[] = {v, v + 16};
    PutF(v, at[0]); PutF(v + 4, at[1]); PutF(v + 8, at[2]); PutF(v + 16, dx); PutF(v + 20, dy); PutF(v + 24, dz);
    ctx->fpr[1].d = double(radius);
    return Call(ctx, 0x800B8FE0, {0x802685E0u, values[0], values[1], mask}) != 0;      // CMapPcs::CheckHitCylinderNear
}
// Something that already touches a wall does not feel it, and between the posts of a fence a thin line finds nothing. So a
// way only begins where there is room to stand: then a body a little narrower than that feels every wall.
bool Room(CpuContext* ctx, const float* at, float r, uint32_t mask) {
    for (int i = 0; i < 8; ++i) {                            // right across the place, from every side: also a wall through its middle is met
        const float x = std::sin(i * 0.7854f) * r, z = std::cos(i * 0.7854f) * r, from[3] = {at[0] - x, at[1], at[2] - z};
        if (Bump(ctx, from, 2 * x, 0, 2 * z, 0.4f, mask)) return false;
    }
    return true;
}
struct Cell { int x, z, level; bool operator<(const Cell& o) const { return std::tie(x, z, level) < std::tie(o.x, o.z, o.level); } };
struct {
    std::string place;
    std::map<Cell, std::pair<float, int>> cells;
    std::vector<Cell> open;
    size_t next = 0, told = 0;
    int serial = 0, saidAt = 0;
    bool whole = false;
} g_ground;
void GroundAdd(int x, int z, float y) {
    const Cell c{x, z, int(std::floor(y / 12))};
    for (const int d : {0, 1, -1}) if (const auto it = g_ground.cells.find({x, z, c.level + d}); it != g_ground.cells.end() && std::fabs(it->second.first - y) < 8) return;
    g_ground.cells[c] = {y, 0}; g_ground.open.push_back(c);
}
void GroundStep(CpuContext* ctx, uint32_t p, const std::string& place) {
    constexpr float kSide = 8;
    auto& g = g_ground;
    const int again = int(reinterpret_cast<std::atomic<uint32_t>*>(Shared() + kPads + 0x40)->load());     // the player looks once more: a gate has opened
    static int asked = 0;
    if (place != g.place || asked != again) {
        asked = again;
        g.place = place; g.cells.clear(); g.open.clear(); g.next = g.told = 0; g.whole = false; g.saidAt = g_now; ++g.serial;
        GroundAdd(int(std::lround(GetF(p + kAt) / kSide)), int(std::lround(GetF(p + kAt + 8) / kSide)), GetF(p + kAt + 4));
    }
    if (g.whole) return;
    const uint32_t mask = Mem::Read32(p + kSolid), hit = Scratch() + 0x5740;
    const float half = GetF(p + 0x134);
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(GuestClock::Speed() > 2 ? 2500 : 4000);
    while (g.next < g.open.size() && g.next < 40000 && std::chrono::steady_clock::now() < end) {
        const Cell c = g.open[g.next++];
        const float middle[3] = {c.x * kSide, g.cells[c].first + 5 + half, c.z * kSide};
        if (!Room(ctx, middle, 1.4f, mask)) continue;            // on a wall: from there it would go on to both of its sides
        std::map<std::pair<float, float>, bool> room;
        for (int way = 0; way < 8; ++way) {
            const int dx = (way == 0 || way == 4 || way == 5) - (way == 1 || way == 6 || way == 7), dz = (way == 2 || way == 4 || way == 6) - (way == 3 || way == 5 || way == 7);
            float at[3] = {};
            bool free = false, low = false;                      // low: something is in the way that ends below the knees
            for (const float side : {0.f, 3.f, -3.f}) {        // a narrow bridge can lie beside the middle of the squares
                if (free) break;
                at[0] = c.x * kSide; at[1] = g.cells[c].first + 5 + half; at[2] = c.z * kSide;
                at[0] = c.x * kSide - dz * side; at[2] = c.z * kSide + dx * side;
                const auto spot = std::pair(dz * side, dx * side);
                if (const auto it = room.find(spot); it != room.end() ? !it->second : !(room[spot] = Room(ctx, at, half * 0.64f, mask))) continue;
                if (side != 0) { const float mid[3] = {c.x * kSide, at[1], c.z * kSide}; if (Bump(ctx, mid, -dz * side, 0, dx * side, 1, mask)) continue; }
                free = true; low = false;
                for (int step = 0; step < 2 && free; ++step) {
                    for (const float wide : {1.f, 0.58f}) if (free) free = !Bump(ctx, at, dx * kSide / 2, 0, dz * kSide / 2, half * wide, mask);
                    if (!free) break;
                    const float knee[3] = {at[0], at[1] - 3.5f, at[2]};
                    low |= Bump(ctx, knee, dx * kSide / 2, 0, dz * kSide / 2, half, mask);
                    at[0] += dx * kSide / 2; at[2] += dz * kSide / 2;
                    if (!Bump(ctx, at, 0, -20, 0, half, mask)) { free = false; break; }
                    Call(ctx, 0x800B8FB0, {0x802685E0u, hit});
                    at[1] = GetF(hit + 4) + 5;
                }
            }
            if (!free) continue;
            g.cells[c].second |= (low ? 0x101 : 1) << way;
            GroundAdd(c.x + dx, c.z + dz, at[1] - 5 - half);
        }
    }
    g.whole = g.next >= g.open.size() || g.next >= 40000;
    if (!g.whole && g_now - g.saidAt < 40) return;
    g.saidAt = g_now;
    std::string text = "{\"serial\":" + std::to_string(g.serial) + ",\"place\":" + Out::Quote(place) + ",\"whole\":" + (g.whole ? "1" : "0") + ",\"cells\":[";
    char b[64];
    bool first = true;
    for (const auto& [c, v] : g.cells) { std::snprintf(b, sizeof b, "%s[%d,%d,%.1f,%d]", first ? "" : ",", c.x, c.z, v.first, v.second); text += b; first = false; }
    Write(kGround, kBook - kGround, text + "]}");
    if (g.whole) RT_LOG(RT_TAG_OS) << "bot: the ground of " << place << " has " << g.cells.size() << " squares" << std::endl;
}

// ---- what is there
std::string Statuses(uint32_t work) {
    Rows r;
    for (uint32_t i = 0; i < 39; ++i) if (const int v = int16_t(Mem::Read16(work + 0x3E + i * 2)); v > 0) r.Add('[' + std::to_string(i) + ',' + std::to_string(v) + ']');
    return r.Done();
}
void Body(Out& o, uint32_t object) {
    const uint32_t work = Mem::Read32(object + kWorkOf);
    o.Spot("at", object + kAt).Real("turn", GetF(object + kTurnAt)).Int("hp", Mem::Read16(work + 0x1C)).Int("full", Mem::Read16(work + 0x1A));
    o.Int("state", int32_t(Mem::Read32(object + kStateNow))).Int("sub", int32_t(Mem::Read32(object + kSub))).Int("frame", int32_t(Mem::Read32(object + kStateFrame)));
    o.Int("screen", Mem::Read32(object + kOnScreen) & 1).Raw("sta", Statuses(work));
}
void Aim(Out& o, uint32_t object) {
    o.Int("spell", int32_t(Mem::Read32(object + kSpell))).Int("charged", int32_t(Mem::Read32(object + kCharged))).Int("released", int32_t(Mem::Read32(object + kReleased))).Spot("aim", object + kAimAt);
}
int Thing(uint32_t o) { return Valid(o) ? Kind(o) * 1000 + int(Mem::Read32(o + kNumber)) % 1000 : 0; }

// Whatever else the scripts have placed near us: switches, crates, plates, spheres, sleeping people. The bot knows them by the
// names of their classes. Looked at five times a second; they hardly change.
std::string Things(uint32_t p) {
    static std::string kept = "[]";
    static int at = -99;
    if (g_now - at < 5 && g_now >= at) return kept;
    at = g_now;
    Rows rows;
    int n = 0;
    uint32_t o = Mem::Read32(kFirst + kNext);
    for (int i = 0; i < 600 && n < 120 && Valid(o) && o != kFirst; ++i, o = Mem::Read32(o + kNext)) {
        if (!Alive(o) || !IsThing(o) || IsItem(o)) continue;
        const float x = GetF(o + kAt), z = GetF(o + kAt + 8);
        if ((x == 0 && z == 0) || std::hypot(x - GetF(p + kAt), z - GetF(p + kAt + 8)) > 450) continue;
        const std::string name = ScriptClassName(o);
        if (name.empty() || name == "Monster_Logic" || name.rfind("Player", 0) == 0) continue;
        Rows v;
        for (const int k : {0, 1, 2, 3, 4, 5, 18, 19, 20, 21, 22, 23, 13, 14}) v.Add(std::to_string(int32_t(Mem::Read32(Var(o, k)))));
        rows.Add(Out().Str("is", name).Spot("at", o + kAt).Int("kind", Kind(o)).Int("open", (Mem::Read32(o + 0x1C0) & 0x80000) != 0).Raw("v", v.Done()).Done());
        ++n;
    }
    return kept = rows.Done();
}

std::string See(CpuContext* ctx) {
    Out out;
    const bool travelling = FfccOnlineTravelling();
    const Scene around = travelling ? Around() : Scene();
    const View v = Look();
    const std::string scene = SceneName();
    out.Int("frame", g_now).Str("scene", scene).Int("map", int(Mem::Read32(kGameAt + 8 + 0x13CC) >> 16)).Int("shown", Mem::Read32(kFlat + 0x12A0)).Int("online", travelling);
    out.Int("mode", int32_t(Mem::Read32(kMenuPcs + 0x740))).Int("paused", FfccMenus::Paused()).Int("halt", (Mem::Read32(kFlat + 0x12A0) & 0x10) && Mem::Read32(0x80244340u + 0x1254) == 2).Int("speed", GuestClock::Speed());
    out.Raw("menu", BotMenu()).Raw("options", BotOptions());
    if (const uint32_t t = Mem::Read32(kMenuPcs + 0x82C); Valid(t)) {
        Rows r;
        for (uint32_t i = 0; i < 0x40; i += 2) r.Add(std::to_string(int16_t(Mem::Read16(t + i))));
        out.Raw("page", r.Done());                       // the state of the game's own full screen menus: title, world map, prizes
    }
    // Message windows: 0 still writing, 1 and 2 for a button, 3 a choice
    Rows windows;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] = (ctx->gpr[1] - 0x400) & ~0x1Fu;
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t w = Mem::Read32(kMenuPcs + 0x10C + i * 4);
        if (!Valid(w) || !Mem::Read32(w + 8) || Mem::Read32(w + 0xC) > 1) continue;
        windows.Add(Out().Int("n", i).Int("state", Mem::Read32(w + 0xC)).Int("waits", int32_t(Call(ctx, 0x80099440, {w + 0x1C}))).Int("choice", int32_t(Mem::Read32(w + 0x1C + 0x3D18 - kChoiceShift)))
                          .Int("choices", int32_t(Mem::Read32(w + 0x1C + 0x3D14 - kChoiceShift))).Int("buttons", int32_t(Mem::Read32(w + 0x3D90 - kWindowShift))).Done());
    }
    out.Raw("windows", windows.Done());

    // the caravan
    Rows members;
    for (const Member& m : v.members) members.Add(Out().Str("name", m.name).Int("head", m.head).Int("online", m.online).Int("out", m.out).Int("me", Mine(m)).Done());
    const bool lead = travelling && (IsHost(around.me) || ((around.area.empty() || around.host == around.me) && std::any_of(v.members.begin(), v.members.end(), [](const Member& m) { return m.head && Mine(m); })));
    out.Raw("caravan", Out().Int("connected", v.connected).Int("joined", v.joined).Int("stored", v.stored).Str("me", around.me).Str("area", around.area).Str("areaHost", around.host).Int("host", lead)
                            .Str("trouble", v.trouble).Raw("members", members.Done()).Done());
    if (travelling) { const Caravan& c = OptionsNow(); out.Raw("rules", Out().Int("moogle", c.moogle).Int("pace", c.pace).Int("circle", c.circle).Int("loot", c.loot).Int("prizes", c.prizes).Int("limit", c.limit).Done()); }

    Rows mine;
    const bool one = Mem::Read8(kGameAt + 8) != 0;
    if (const uint32_t p = Player(0); p) {
        for (uint32_t i = 0; i < 4; ++i) if (const uint32_t o = Player(i); o && !(one && i == 1)) {
            const uint32_t work = Mem::Read32(o + kWorkOf);
            Out me;
            me.Int("slot", i).Int("tribe", Mem::Read16(work + 0x3E0)).Int("menu", FfccMenus::Open(i));
            Body(me, o); Aim(me, o);
            me.Int("might", Mem::Read16(work + 0x1E)).Int("magic", Mem::Read16(work + 0x20)).Int("guard", Mem::Read16(work + 0x22)).Int("miasma", Mem::Read32(o + kMiasma)).Int("carries", Thing(Mem::Read32(o + kCarries)));
            me.Int("target", Thing(Mem::Read32(o + kTarget))).Int("talk", Thing(Mem::Read32(o + kSecond))).Int("commandMode", int16_t(Mem::Read16(o + kCommandMode))).Int("command", int16_t(Mem::Read16(work + 0x224)));
            me.Int("free", (Mem::Read8(o + 0x9A) >> 7) & (Mem::Read8(o + 0x63C) >> 7)).Int("gil", Mem::Read32(work + 0x200));
            if (const uint32_t moves = Mem::Read32(kGameAt + 0xC7E0); Valid(moves)) {          // the rhythm of a combo: from, to, when the next blow begins; when this one lands
                Rows beat;
                for (uint32_t n = 0; n < 3; ++n) {
                    const uint32_t row = moves + (Mem::Read16(work + 0x03E2) + Mem::Read16(work + 0x3E0) * 2) * 0x1CA + n * 18;
                    beat.Add('[' + std::to_string(Mem::Read16(row + 12)) + ',' + std::to_string(Mem::Read16(row + 14)) + ',' + std::to_string(Mem::Read16(row + 16)) + ',' + std::to_string(Mem::Read16(row)) + ']');
                }
                me.Raw("beat", beat.Done()).Int("chain", Mem::Read32(o + 0x6CC));
            }
            Rows commands, bag;
            const uint32_t slots = std::min<uint32_t>(Mem::Read16(work + 0xBAA), 8);
            for (uint32_t n = 0; n < slots; ++n) {
                const int ref = int16_t(Mem::Read16(work + 0x204 + n * 2));
                const int both = int16_t(Mem::Read16(work + 0x214 + n * 2));                  // put together with the next ones: what they are now; -1: one of those
                commands.Add(std::to_string(both > 0 ? both : n >= 2 && both == 0 && ref >= 0 && ref < 64 ? int16_t(Mem::Read16(work + 0xB6 + uint32_t(ref) * 2)) : 0));
            }
            for (uint32_t n = 0; n < 64; ++n) if (const int item = int16_t(Mem::Read16(work + 0xB6 + n * 2)); item > 0) bag.Add(std::to_string(item));
            me.Raw("commands", commands.Done()).Raw("bag", bag.Done());
            const auto shorts = [](uint32_t at, uint32_t n) { Rows out; for (uint32_t k = 0; k < n; ++k) out.Add(std::to_string(int16_t(Mem::Read16(at + k * 2)))); return out.Done(); };
            me.Raw("refs", shorts(work + 0x204, slots)).Raw("gear", shorts(work + 0xAC, 4)).Raw("slots", shorts(work + 0xB6, 64));
            Rows artifacts;
            for (uint32_t n = 0; n < 96; ++n) if (const int item = int16_t(Mem::Read16(work + 0x136 + n * 2)); item > 0) artifacts.Add(std::to_string(item));
            me.Raw("artifacts", artifacts.Done()).Int("request", int16_t(Mem::Read16(work + 0xBE0)));
            if (const uint32_t menu = FfccMenus::Value(i, kMenuPcs + 0x82C); menu >= 0x80000000u && menu < 0x98000000u) {        // the open page: CmdState, EquipMenuState
                const uint32_t tab = FfccMenus::Value(i, kMenuPcs + 0x864), list = 0x96800000u + i * 0x2800u;      // m_singleMenuMode and, in the same word, its phase; the list as in ffcc_menus.cpp, kLetters
                me.Raw("sheet", Out().Int("tab", int16_t(tab >> 16)).Int("phase", int16_t(tab)).Int("mode", int16_t(Mem::Read16(menu + 0x30))).Int("step", int16_t(Mem::Read16(menu + 0x12))).Int("row", int16_t(Mem::Read16(menu + 0x26)))
                                    .Int("item", int16_t(Mem::Read16(menu + 0x28))).Int("top", int16_t(Mem::Read16(menu + 0x34))).Raw("list", shorts(list, std::clamp<int>(int16_t(Mem::Read16(list)), 1, 70))).Done());
            }
            if (const uint32_t shop = FfccMenus::Value(i, kMenuPcs + 0x878); shop >= 0x80000000u && shop < 0x98000000u) {       // CShopMenu
                const auto word = [&](uint32_t at) { return int32_t(Mem::Read32(shop + at)); };
                me.Raw("shop", Out().Int("mode", word(4)).Int("next", word(8)).Int("sub", word(0x10)).Int("type", word(0x14)).Int("top", word(0x24)).Int("row", word(0x28)).Int("yes", word(0x3C)).Int("quantity", word(0x44))
                                    .Int("choice", Mem::Read8(shop + 0x48)).Int("count", word(0x4C)).Raw("table", [&] { Rows t; for (uint32_t k = 0; k < 64 && int32_t(k) < word(0x4C); ++k) t.Add(std::to_string(word(0x50 + k * 4))); return t.Done(); }())
                                    .Raw("goods", shorts(work + 0xBE6, std::min<uint32_t>(Mem::Read16(work + 0xBE4), 17))).Int("rate", int16_t(Mem::Read16(work + 0xBE2))).Done());
            }
            mine.Add(me.Done());
        }
        out.Real("yaw", GetF(0x802688A0u)).Real("circle", GetF(kCircle));
        if (const uint32_t c = Mem::Read32(kChalice); Valid(c)) out.Raw("chalice", Out().Spot("at", c + kAt).Done());
        if (one && Player(1)) out.Raw("moogle", Out().Spot("at", Player(1) + kAt).Int("carries", Thing(Mem::Read32(Player(1) + kCarries))).Int("away", StandsMoogle(Player(1))).Int("stays", (Mem::Read8(kMoogle) & 0x80) != 0).Done());
        Rows friends;
        for (const Traveller& t : around.others) if (t.caravan == around.caravan) for (const Actor& a : t.actors) {
            Out f;
            f.Str("id", t.id).Int("slot", a.slot).Str("name", a.name).Int("host", t.id == around.host).Int("menu", a.menu).Raw("at", '[' + Out::Num(a.x) + ',' + Out::Num(a.y) + ',' + Out::Num(a.z) + ']').Int("hp", a.hp).Int("full", a.maxHp).Str("motion", a.motion);
            if (const uint32_t o = Stand(t.id + "/" + std::to_string(a.slot))) {
                Aim(f, o);
                f.Int("stands", 1).Int("state", int32_t(Mem::Read32(o + kStateNow))).Int("sub", int32_t(Mem::Read32(o + kSub))).Int("carries", Thing(Mem::Read32(o + kCarries))).Raw("sta", Statuses(Mem::Read32(o + kWorkOf)));
            } else f.Int("stands", 0);
            friends.Add(f.Done());
        }
        out.Raw("friends", friends.Done());
        Rows monsters, items, locks, chests, exits;
        for (uint32_t i = 0; i < 64; ++i) if (const uint32_t o = Mem::Read32(kMonsters + i * 4); Valid(o) && Alive(o) && Valid(Mem::Read32(o + kWorkOf))) {
            const uint32_t work = Mem::Read32(o + kWorkOf);
            Out m;
            m.Int("n", i).Int("kind", Mem::Read16(work + 0x14)).Int("base", int32_t(Mem::Read32(work + 0x10))).Int("spell", int32_t(Mem::Read32(o + kSpell)));
            m.Int("open", (Mem::Read32(o + 0x1C0) & 0x80000) != 0).Int("branch", int32_t(Mem::Read32(o + 0x6D0))).Int("chief", Mem::Read32(Var(o, 1)) == 11);       // can it be hit at all; the form of a boss
            Body(m, o);
            Rows weak;
            for (uint32_t k = 0; k < 11; ++k) weak.Add(std::to_string(Mem::Read16(work + 0x28 + k * 2)));
            if (Mem::Read32(Var(o, 1)) == 11 || GetF(o + 0x134) > 24) {      // a big one: where its parts are that a blow can hit (CGObject::m_damageColliders)
                Rows parts;
                for (uint32_t k = 0; k < 8; ++k) {
                    const uint32_t c = o + 0x360 + k * 0x28;
                    const float wide = GetF(c + 0x1C), high = GetF(c + 0x20);
                    if (!Mem::Read32(c + 0x24) || wide <= 0 || high <= 0) continue;
                    parts.Add('[' + Out::Num(GetF(c + 0xC)) + ',' + Out::Num(GetF(c + 0x10)) + ',' + Out::Num(GetF(c + 0x14)) + ',' + Out::Num(wide) + ',' + Out::Num(high) + ']');
                }
                m.Raw("parts", parts.Done());
            }
            m.Raw("weak", weak.Done()).Int("might", Mem::Read16(work + 0x1E)).Int("guard", Mem::Read16(work + 0x22)).Real("size", GetF(o + 0x134)).Int("key", Mem::Read32(Var(o, 19)) >> 28).Int("holds", (Mem::Read32(Var(o, 2)) & 32) != 0);
            monsters.Add(m.Done());
        }
        const int exitClass = ScriptClass("MapJump");
        uint32_t o = Mem::Read32(kFirst + kNext);
        for (int i = 0; i < 600 && Valid(o) && o != kFirst; ++i, o = Mem::Read32(o + kNext)) {
            if (!Alive(o)) continue;
            if (IsItem(o)) items.Add(Out().Int("kind", Kind(o)).Int("n", Mem::Read32(o + kNumber)).Spot("at", o + kAt).Int("mode", Mem::Read32(Var(o, 5))).Int("state", Mem::Read32(o + kStateNow)).Int("held", Mem::Read32(o + 0x550) != 0).Done());
            else if (IsThing(o) && Kind(o) == kLockKind) { const uint32_t n = Mem::Read32(Var(o, 1)); locks.Add(Out().Int("n", n).Spot("at", o + kAt).Int("open", Mem::Read32(ScriptGlobal(43 + int(n & 7)))).Done()); }
            else if (IsThing(o) && Kind(o) == kChestKind) chests.Add(Out().Int("n", Mem::Read32(o + kNumber)).Spot("at", o + kAt).Int("open", Mem::Read32(Var(o, 5)) == 32).Done());
            else if (exitClass >= 0 && int16_t(Mem::Read16(o + kClass)) == exitClass && Mem::Read8(o + 0x50))      // CGQuadObj, an area on the ground: how many corners, from, to, height
                exits.Add(Out().Int("n", Mem::Read32(Var(o, 0))).Raw("at", '[' + Out::Num((GetF(o + 0x94) + GetF(o + 0x9C)) / 2) + ',' + Out::Num(GetF(o + 0xA4)) + ',' + Out::Num((GetF(o + 0x98) + GetF(o + 0xA0)) / 2) + ']').Done());
        }
        out.Raw("monsters", monsters.Done()).Raw("items", items.Done()).Raw("locks", locks.Done()).Raw("chests", chests.Done()).Raw("exits", exits.Done());
        if (const uint32_t p = Player(0)) out.Raw("things", Things(p));
        Rows stage;
        for (int i = 51; i < 59; ++i) stage.Add(std::to_string(int32_t(Mem::Read32(ScriptGlobal(i)))));
        out.Raw("stage", stage.Done());
        out.Int("boss", int32_t(Mem::Read32(kFlat + 0x12E8))).Int("element", int32_t(Mem::Read32(kGameAt + 8 + 0x10B4))).Int("act", int16_t(Mem::Read16(kGameAt + 8 + 0x11CC + 200)));
        out.Int("town", Mem::Read32(kFlat + 0x12AC) != 0).Int("year", int32_t(Mem::Read32(kGameAt + 8 + 8)));
        if (scene.rfind("last_", 0) == 0) out.Int("answer", int32_t(Mem::Read32(ScriptGlobal(2037))));                // the bot has read the diary
    }
    out.Raw("me", mine.Done());
    if (scene == "world") {
        const std::optional<Cart> cart = MapCart();
        const uint32_t work = kGameAt + 8;                    // CGame::CGameWork
        Rows myrrh, streams, won;
        for (uint32_t i = 0; i < 14; ++i) { myrrh.Add(std::to_string(int32_t(Mem::Read32(work + 0x64 + i * 4)))); won.Add(std::to_string(Mem::Read8(work + 0x10CC + (200 + i) / 8) >> ((200 + i) % 8) & 1)); }
        for (uint32_t i = 0; i < 4; ++i) streams.Add(std::to_string(int32_t(Mem::Read32(work + 0x10B8 + i * 4))));
        out.Int("element", int32_t(Mem::Read32(work + 0x10B4)));
        out.Raw("journey", Out().Int("node", int32_t(Mem::Read32(ScriptGlobal(61)))).Int("before", int32_t(Mem::Read32(ScriptGlobal(62)))).Int("stop", cart ? cart->stop : -2)
                                .Real("x", cart ? cart->x : 0).Real("z", cart ? cart->z : 0)
                                .Int("year", int32_t(Mem::Read32(work + 8))).Int("drops", int32_t(Mem::Read32(work + 0xC))).Raw("myrrh", myrrh.Done()).Raw("streams", streams.Done()).Raw("won", won.Done()).Done());
    }
    if (const uint32_t ring = Mem::Read32(0x8032EEA8u), state = Mem::Read32(kMenuPcs + 0x82C); PrizesOpen() && Valid(ring) && Valid(state)) {      // BonusSummaryData and BonusMenuState, as in online_prizes.cpp
        Rows offered;
        for (uint32_t i = 0; i < 8; ++i) offered.Add(std::to_string(int16_t(Mem::Read16(ring + 0xA + i * 2))));
        out.Raw("ring", Out().Raw("items", offered.Done()).Int("taken", Mem::Read8(ring + 8)).Int("missing", Mem::Read8(ring + 9)).Int("pointer", int16_t(Mem::Read16(state + 0x26))).Int("turn", int16_t(Mem::Read16(state + 0xE))).Int("phase", int16_t(Mem::Read16(state + 0x1C))).Done());
    }
    out.Int("prizes", PrizesOpen()).Real("leaving", ShareFade());
    *ctx = *registers;
    return out.Done();
}
// WIICOMPILED_BOT_PREPARED=<n>: a character who has been through n levels, for tests of what comes late in the game: the
// artifacts of so many levels, armour that goes with them, and the stones one has found by the time one meets a boss.
// Done once before the player may move, and again after a defeat; nothing of it belongs to playing.
void Prepare(CpuContext* ctx, uint32_t p) {
    static const int levels = [] { const char* const v = std::getenv("WIICOMPILED_BOT_PREPARED"); return v ? std::clamp(std::atoi(v), 0, 14) : 0; }();
    // for each level: strength, magic or defence in turn, now and then a heart or room for a command (item numbers)
    static constexpr int16_t kFound[14][3] = {{228, 221, 175}, {164, 183, 208}, {229, 165, 210}, {167, 187, 211}, {230, 169, 212}, {170, 186, 213}, {231, 171, 214},
                                              {222, 172, 200}, {173, 188, 215}, {174, 189, 216}, {180, 190, 203}, {181, 191, 218}, {168, 201, 217}, {179, 202, 192}};
    if (!levels) return;
    const uint32_t work = Mem::Read32(p + kWorkOf);
    if (int16_t(Mem::Read16(work + 0x136 + (228 - 0x9F) * 2)) == 228) return;
    for (int level = 0; level < levels; ++level) for (const int16_t item : kFound[level]) Mem::Write16(work + 0x136 + uint32_t(item - 0x9F) * 2, uint16_t(item));
    if (const int16_t armour = int16_t(Mem::Read16(work + 0xAE)); armour >= 0 && armour < 64) Mem::Write16(work + 0xB6 + uint32_t(armour) * 2, levels > 8 ? 72 : levels > 3 ? 71 : 70);
    // and the weapon that a smith would have made by then: of those this one may carry (CMenuPcs::ChkEquipPossible), by strength
    if (const int16_t weapon = int16_t(Mem::Read16(work + 0xAC)); weapon >= 0 && weapon < 64) {
        std::vector<std::pair<int, int>> fits;
        const uint32_t table = Mem::Read32(kGameAt + kItemTable), slot = work + 0xB6 + uint32_t(weapon) * 2;
        for (int item = 1; item < 0x45; ++item)
            if (Mem::Read16(table + uint32_t(item) * kRow) == 1 && Call(ctx, 0x8014624C, {kMenuPcs, uint32_t(item)}) & 0xFF) fits.push_back({Mem::Read16(table + uint32_t(item) * kRow + 6), item});
        std::sort(fits.begin(), fits.end());
        if (!fits.empty()) Mem::Write16(slot, uint16_t(std::max(fits[(fits.size() - 1) * size_t(levels) / 14], {int(Mem::Read16(table + Mem::Read16(slot) * kRow + 6)), int(Mem::Read16(slot))}).second));
    }
    const uint32_t scratch = Scratch() + 0x5780;
    Call(ctx, 0x8009FA44, {work});                          // CCaravanWork::CalcStatus: also how many commands there is room for
    uint32_t slot = 2;
    for (const int stone : {261, 263, 256, 258, 257}) {
        while (slot < Mem::Read16(work + 0xBAA) && slot < 8 && int16_t(Mem::Read16(work + 0x204 + slot * 2)) >= 0) ++slot;
        if (slot >= Mem::Read16(work + 0xBAA) || slot >= 8) break;
        if (Call(ctx, 0x800A1F08, {work, uint32_t(stone), scratch})) Mem::Write16(work + 0x204 + slot * 2, uint16_t(Mem::Read32(scratch)));
    }
    Mem::Write16(work + 0x1C, Mem::Read16(work + 0x1A));
    RT_LOG(RT_TAG_OS) << "bot: prepared as after " << levels << " levels: health " << Mem::Read16(work + 0x1A) << ", strength " << Mem::Read16(work + 0x1E) << ", magic " << Mem::Read16(work + 0x20)
                      << ", defence " << Mem::Read16(work + 0x22) << std::endl;
}
} // namespace BotCode

void BotFrame(CpuContext* ctx) {
    using namespace BotCode;
    if (!Shared()) return;
    ++g_now;
    try {
        Book();
        GuestClock::Change(int(reinterpret_cast<std::atomic<uint32_t>*>(Shared() + kPads + 0x44)->load()));      // 0: as it is
        Write(kSeen, kPads - kSeen, See(ctx));
        const uint32_t p = Player(0);
        const std::string scene = SceneName();
        if (p && scene != "world" && (Mem::Read32(kFlat + 0x12A0) & 1) && !FfccMenus::Paused()) {
            const auto registers = std::make_unique<CpuContext>(*ctx);
            ctx->gpr[1] = (ctx->gpr[1] - 0x400) & ~0x1Fu;
            Prepare(ctx, p);
            GroundStep(ctx, p, scene + "/" + std::to_string(Mem::Read32(kGameAt + 8 + 0x13CC)));
            *ctx = *registers;
        }
    } catch (const ::Memory::AccessViolation&) {}        // a scene in the middle of being thrown away
}
} // namespace FfccOnline

#endif // RECOMP_PROJECT_FFCC
