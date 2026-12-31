#include "../ffcc_rate.h"
#include "../ffcc_smooth.h"
#include "online_people.h"
#include "online_prizes.h"

#include "../ffcc_wide.h"
#include "../ffcc_menus.h"
#include "online_ghosts.h"
#include "online_looks.h"
#include "online_make.h"
#include "online_map.h"
#include "online_talk.h"

#include "online_client.h"
#include "online_monsters.h"
#include "online_scale.h"
#include "online_skip.h"
#include "online_share.h"
#include "online_stand.h"
#include "online_draw.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <memory>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_80079938(CpuContext* ctx);   // CCharaPcs::calc
extern "C" void func_800216E4(CpuContext* ctx);   // CSystem::ScriptChanging
extern "C" void func_800215CC(CpuContext* ctx);   // CSystem::MapChanging

namespace FfccOnline {
namespace {

using Mem = ::Memory;

// PAL addresses (FFCC-Decomp config/GCCP01/symbols.txt) and structures (include/ffcc).
constexpr uint32_t kShownNow = 0x80299F60u + 0x12A0;      // bit 0: play, not a scene
constexpr uint32_t kGame = 0x8021EEC0u, kParty = kGame + 0xC5B0, kMapId = kGame + 0xC7E8, kScriptName = kGame + 0xC7F4;
constexpr uint32_t kCharaPcs = 0x802E9964u, kCharaStage = kCharaPcs + 0xC0, kLoadStages = kCharaPcs + 0xCC, kAllocStage = kCharaPcs + 0xE4;
constexpr uint32_t kMemory = 0x8023C888u, kStageList = kMemory + 4, kCamera = 0x802687A8u;
constexpr uint32_t kHandleNew = 0x8007717C, kHandleInit = 0x80077080, kHandleAdd = 0x80076CF4, kHandleDelete = 0x80076D38;
constexpr uint32_t kLoadModel = 0x80075E34, kLoadAnim = 0x80075920, kFreeAnim = 0x800754E8, kSetAnim = 0x80075400;
constexpr uint32_t kSetMatrix = 0x8007104C, kSetFrame = 0x800701EC, kCalcMatrix = 0x800723A4, kCalcSkin = 0x800722F4, kSearchNode = 0x80070FC0;
constexpr uint32_t kCreateStage = 0x8001EA28;
constexpr uint32_t kHandleSize = 0x194, kNodeSize = 0xC0, kNodeMatrix = 0x6C;
constexpr uint32_t kCrowdMemory = 0x91000000u, kCrowdSize = 32u << 20;      // MEM2: a GameCube game never uses it
constexpr uint32_t kChara = 0x802E78E0u, kPoseIndex = kChara + 0x2060, kPoseBuffers = kChara + 0x2064;
constexpr uint32_t kPoseMemory = 0x93000000u, kPoseSize = 0x58000u, kPoseBlocks = 24;       // twice: one is drawn while the other is filled
constexpr uint32_t kTextAt = 0x5000, kMatrixAt = 0x5100;

constexpr int kMostPeople = 40;
constexpr double kBehind = 5;       // frames other players are shown late, so that there is always a next position to move to

float ReadFloat(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void WriteFloat(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Ram(uint32_t a) { return (a >= 0x80000000u && a < 0x81800000u) || (a >= kCrowdMemory && a < kCrowdMemory + kCrowdSize); }
std::string ReadText(uint32_t a, size_t most) {
    std::string s;
    while (s.size() < most) { const char c = char(Mem::Read8(a + uint32_t(s.size()))); if (!c) break; s += c; }
    return s;
}
uint32_t Text(const std::string& s) { PutString(Scratch() + kTextAt, s, 32); return Scratch() + kTextAt; }

uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}

// ---- a memory pool of our own: the game's has no room for a crowd
uint32_t g_stage = 0;
int64_t g_time = 0;                // game frames
uint32_t Stage(CpuContext* ctx) {
    if (g_stage) return g_stage;
    // CreateStage looks for room between the pools it knows. Show it an empty list over the unused memory.
    uint32_t saved[4];
    for (uint32_t i = 0; i < 4; ++i) saved[i] = Mem::Read32(kStageList + i * 4);
    Mem::Write32(kStageList, kStageList); Mem::Write32(kStageList + 4, kStageList);
    Mem::Write32(kStageList + 8, kCrowdMemory + kCrowdSize); Mem::Write32(kStageList + 12, kCrowdMemory);
    g_stage = Call(ctx, kCreateStage, {kMemory, kCrowdSize, Text("online crowd"), 0});
    for (uint32_t i = 0; i < 4; ++i) Mem::Write32(kStageList + i * 4, saved[i]);
    RT_LOG(RT_TAG_OS) << "online: crowd memory " << std::hex << g_stage << std::dec << std::endl;
    return g_stage;
}
// While this exists, the character loader takes its memory from our pool.
struct FromOurPool {
    explicit FromOurPool(CpuContext* ctx) {
        const uint32_t stage = Stage(ctx);
        for (uint32_t i = 0; i < kPools; ++i) { saved[i] = Mem::Read32(At(i)); Mem::Write32(At(i), i ? stage : 0); }
    }
    ~FromOurPool() { for (uint32_t i = 0; i < kPools; ++i) Mem::Write32(At(i), saved[i]); }
    static uint32_t At(uint32_t i) {
        // CCharaPcs: a stage that overrides the others, its own and the six for loading; MaterialMan, TextureMan, Chara.
        static const uint32_t at[] = {kAllocStage, kCharaStage, 0x80268C70u + 0x218, 0x8032ECE0u + 4, kChara + 0x2058};
        return i < 5 ? at[i] : kLoadStages + (i - 5) * 4;
    }
    static constexpr uint32_t kPools = 11;
    uint32_t saved[kPools];
};

// Skinned vertices go to a buffer with room for the game's own characters only; ours get buffers of their own.
struct OurPoses {
    OurPoses() : at(kPoseBuffers + (Mem::Read32(kPoseIndex) & 1) * 8), cursor(Mem::Read32(at)), base(Mem::Read32(at + 4)) { Next(0); }
    ~OurPoses() { Mem::Write32(at, cursor); Mem::Write32(at + 4, base); }
    void Room() { if (Mem::Read32(at) > kPoseSize - 0x14000 && block + 1 < kPoseBlocks) Next(block + 1); }
    void Next(uint32_t to) { block = to; Mem::Write32(at, 0); Mem::Write32(at + 4, kPoseMemory + (uint32_t(g_time & 1) * kPoseBlocks + block) * kPoseSize); }
    uint32_t at, cursor, base, block = 0;
};

// ---- one other player's character
struct Person {
    std::string id, key, caravan;
    struct Sample { int64_t time; Actor actor; };
    std::deque<Sample> samples;
    double clock = 0;                  // in game frames of theirs
    int rate = 25;
    uint64_t seen = 0;                 // the last update it was part of

    uint32_t body = 0, weapon = 0, shield = 0;
    int model = -1, variant = 0, weaponNo = 0, weaponVariant = 0, shieldNo = 0;
    int weaponNode = -1, shieldNode = -1, handNode = -1;
    float hand[3] = {};
    bool posed = false;
    std::map<std::string, int> motions;   // -> animation slot, -1: does not exist
    std::string motion;
    float alpha = 0, side = 0, sideGoal = 0;      // side: how far it steps aside
    float stoodX = 0, stoodZ = 0;
    int still = 0;                                // frames without a step
    float headX = 0, headY = 0, headDepth = 0;
    float headWasX = 0, headWasY = 0;             // a game frame ago
    uint32_t posedAt = 0;                         // in which game frame; none while the game is paused
    bool wasVisible = false;
    bool visible = false, broken = false;
};
std::map<std::string, std::unique_ptr<Person>> g_people;
uint64_t g_serial = 0;
int g_still = 0;                       // frames without a step by our own players
std::string g_area;

uint32_t Model(uint32_t handle) { return handle ? Mem::Read32(handle + 0x168) : 0; }
void Delete(CpuContext* ctx, uint32_t& handle) { if (handle) Call(ctx, kHandleDelete, {std::exchange(handle, 0), 1}); }
void Undress(CpuContext* ctx, Person& p) {
    if (p.body) StandUndressed(ctx, p.key);
    Delete(ctx, p.shield); Delete(ctx, p.weapon); Delete(ctx, p.body);
    p.motions.clear(); p.motion.clear();
    p.model = -1; p.weaponNo = p.shieldNo = 0;
}
uint32_t Load(CpuContext* ctx, int kind, int number, int variant, int gender, bool held) {
    FromOurPool pool(ctx);
    uint32_t handle = Call(ctx, kHandleNew, {kHandleSize, g_stage, Text("online"), 0});
    if (!handle) return 0;
    Call(ctx, kHandleInit, {handle});
    Call(ctx, kHandleAdd, {handle});
    Call(ctx, kLoadModel, {handle, uint32_t(kind), uint32_t(number), uint32_t(variant), uint32_t(gender), 0xFFFFFFFFu, 0, held ? 1u : 0u});
    if (!Ram(Model(handle))) Delete(ctx, handle);
    return handle;
}
int Node(CpuContext* ctx, uint32_t handle, const char* name) { return int32_t(Call(ctx, kSearchNode, {Model(handle), Text(name)})); }

// Returns true when something was read from disc; one such step per frame keeps the game smooth.
bool Dress(CpuContext* ctx, Person& p, const Actor& a) {
    if (p.broken) return false;
    const int shown = LookThere(a.worn) ? a.worn : a.model;
    if (p.model != shown || p.variant != a.variant) {
        Undress(ctx, p);
        p.body = Load(ctx, 0, shown, shown == a.model ? a.variant : 0, 0, false);
        if (p.body && shown != a.model) LookMoves(p.body, a.model);
        if (!p.body && shown != a.model) p.body = Load(ctx, 0, a.model, a.variant, 0, false);      // a damaged file: the character's own look
        p.model = shown; p.variant = a.variant;
        if (!p.body) { p.broken = true; return true; }
        p.weaponNode = Node(ctx, p.body, "r_item");
        p.shieldNode = Node(ctx, p.body, "l_item2");
        p.handNode = Node(ctx, p.body, "l_item");
        return true;
    }
    const int gender = a.model / 100 % 2 ? 0 : 1;
    if (p.weaponNo != a.weapon || p.weaponVariant != a.weaponVariant) {
        Delete(ctx, p.weapon);
        p.weaponNo = a.weapon; p.weaponVariant = a.weaponVariant;
        if (a.weapon > 0) p.weapon = Load(ctx, 4, a.weapon, a.weaponVariant, gender, true);
        return true;
    }
    if (p.shieldNo != a.shield) {
        Delete(ctx, p.shield);
        p.shieldNo = a.shield;
        if (a.shield > 0) p.shield = Load(ctx, 4, a.shield, 0, gender, true);
        return true;
    }
    return false;
}

int MotionSlot(CpuContext* ctx, Person& p, const Actor& a) {
    if (a.motion.empty()) return -1;
    const std::string key = a.motion + "/" + std::to_string(a.motionOf);
    if (const auto it = p.motions.find(key); it != p.motions.end()) return it->second;
    if (p.motions.size() >= 60) {
        for (uint32_t i = 0; i < 64; ++i) if (Mem::Read32(p.body + 0x10 + i * 4)) Call(ctx, kFreeAnim, {p.body, i});
        p.motions.clear(); p.motion.clear();
    }
    FromOurPool pool(ctx);
    const int slot = int(p.motions.size());
    const bool ok = Call(ctx, kLoadAnim, {p.body, Text(a.motion), uint32_t(slot), uint32_t(a.motionFlags), 0, uint32_t(a.motionOf), 0xFFFFFFFFu, 0}) != 0;
    return p.motions[key] = ok ? slot : -1;
}

float Turn(float from, float to) { return std::remainder(to - from, 6.2831853f); }

// Where the character is at the person's own clock, between two updates.
Actor Now(Person& p) {
    while (p.samples.size() > 2 && double(p.samples[1].time) <= p.clock) p.samples.pop_front();
    const Person::Sample& a = p.samples.front();
    Actor out = a.actor;
    if (p.samples.size() < 2 || p.clock <= double(a.time)) return out;
    const Person::Sample& b = p.samples[1];
    const float span = float(b.time - a.time), t = std::min(1.0f, float(p.clock - double(a.time)) / span);
    const float dx = b.actor.x - a.actor.x, dy = b.actor.y - a.actor.y, dz = b.actor.z - a.actor.z;
    if (dx * dx + dy * dy + dz * dz < 60 * 60) { out.x += dx * t; out.y += dy * t; out.z += dz * t; }
    else if (t >= 1) { out.x = b.actor.x; out.y = b.actor.y; out.z = b.actor.z; }       // a jump, not a walk
    out.turn += Turn(a.actor.turn, b.actor.turn) * t;
    if (b.actor.motion == a.actor.motion && b.actor.motionOf == a.actor.motionOf) {
        const float step = b.actor.frame - a.actor.frame;
        out.frame += step >= 0 ? step * t : std::min(span * t * 1.2f, b.actor.frame + 1000);
        if (step < 0 && t >= 1) out.frame = b.actor.frame;
    } else if (t >= 1) { out.motion = b.actor.motion; out.motionOf = b.actor.motionOf; out.motionFlags = b.actor.motionFlags; out.frame = b.actor.frame; }
    return out;
}

struct Lens { float view[12], proj[16]; };
Lens Look3D() {
    Lens l;
    for (uint32_t i = 0; i < 12; ++i) l.view[i] = ReadFloat(kCamera + 4 + i * 4);
    for (uint32_t i = 0; i < 16; ++i) l.proj[i] = ReadFloat(kCamera + 0x94 + i * 4);
    return l;
}
// Screen position in the menus' 640x448 space; false behind the camera.
bool Project(const Lens& l, float x, float y, float z, float& sx, float& sy, float& depth) {
    float v[4] = {0, 0, 0, 1}, c[4];
    for (int i = 0; i < 3; ++i) v[i] = l.view[i * 4] * x + l.view[i * 4 + 1] * y + l.view[i * 4 + 2] * z + l.view[i * 4 + 3];
    for (int i = 0; i < 4; ++i) c[i] = l.proj[i * 4] * v[0] + l.proj[i * 4 + 1] * v[1] + l.proj[i * 4 + 2] * v[2] + l.proj[i * 4 + 3] * v[3];
    if (c[3] < 1) return false;
    sx = 320 + 320 * c[0] / c[3]; sy = 224 - 224 * c[1] / c[3]; depth = c[3];
    return true;
}

void Hold(CpuContext* ctx, const Person& p, uint32_t handle, int node, const Actor& a, uint32_t flags, float depth) {
    if (!handle) return;
    const uint32_t model = Model(handle), nodes = Mem::Read32(Model(p.body) + 0xA8), m = Scratch() + kMatrixAt;
    if (node < 0 || !Ram(nodes)) { Mem::Write32(handle + 8, flags & ~1u); return; }
    for (uint32_t i = 0; i < 12; ++i) Mem::Write32(m + i * 4, Mem::Read32(nodes + uint32_t(node) * kNodeSize + kNodeMatrix + i * 4));
    WriteFloat(m + 12, ReadFloat(m + 12) + a.x); WriteFloat(m + 28, ReadFloat(m + 28) + a.y); WriteFloat(m + 44, ReadFloat(m + 44) + a.z);
    Call(ctx, kSetMatrix, {model, m});
    Call(ctx, kCalcMatrix, {model});
    if (p.visible) Call(ctx, kCalcSkin, {model});
    WriteFloat(model + 0x9C, p.alpha);
    Mem::Write8(model + 0xA0, uint8_t((Mem::Read8(model + 0xA0) & ~0x20) | (p.visible ? 0x20 : 0)));
    Mem::Write32(handle + 8, flags);
    WriteFloat(handle + 0xC, depth);
}

void Pose(CpuContext* ctx, Person& p, const Actor& a, const Lens& lens, uint32_t sceneFlags, float shade, bool ghost) {
    const uint32_t model = Model(p.body);
    if (!Ram(model)) return;
    if (const int slot = MotionSlot(ctx, p, a); slot >= 0) {
        const std::string key = a.motion + "/" + std::to_string(a.motionOf);
        if (p.motion != key) { Call(ctx, kSetAnim, {p.body, uint32_t(slot), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0}); p.motion = key; }
        ctx->fpr[1].d = double(a.frame);
        Call(ctx, kSetFrame, {model});
    }
    const float s = std::sin(a.turn) * a.scale, c = std::cos(a.turn) * a.scale;
    const float matrix[12] = {c, 0, s, a.x, 0, a.scale, 0, a.y, -s, 0, c, a.z};
    for (uint32_t i = 0; i < 12; ++i) WriteFloat(Scratch() + kMatrixAt + i * 4, matrix[i]);
    Call(ctx, kSetMatrix, {model, Scratch() + kMatrixAt});
    Mem::Write32(model + 0x98, a.parts);

    p.headWasX = p.headX; p.headWasY = p.headY; p.wasVisible = p.visible; p.posedAt = FfccSmooth::Tick();
    float x = 0, y = 0, depth = 1e6f;
    p.visible = Project(lens, a.x, a.y + 10, a.z, x, y, depth) && depth < 1500;
    const float size = 30 * 320 * std::abs(lens.proj[0]) / depth;       // close to the camera they reach far into the picture
    p.visible = p.visible && std::abs(x - 320) < 320 * FfccWide::Factor() + size && std::abs(y - 224) < 224 + 2 * size;
    if (!Project(lens, a.x, a.y + 28 * a.scale, a.z, p.headX, p.headY, p.headDepth)) p.visible = false;
    p.alpha += std::clamp((ghost ? 0.5f : 1.0f) - p.alpha, -0.05f, 0.05f);
    Call(ctx, kCalcMatrix, {model});
    if (p.visible) Call(ctx, kCalcSkin, {model});
    WriteFloat(model + 0x9C, p.alpha);
    Mem::Write8(model + 0xA0, uint8_t((Mem::Read8(model + 0xA0) & ~0x20) | (p.visible ? 0x20 : 0)));
    const uint32_t flags = p.visible ? sceneFlags | 1u : sceneFlags & ~1u;
    Mem::Write32(p.body + 8, flags);
    WriteFloat(p.body + 0xC, depth);
    WriteFloat(p.body + 0x11C, shade);
    if (const uint32_t nodes = Mem::Read32(model + 0xA8); p.handNode >= 0 && Ram(nodes)) {
        const uint32_t m = nodes + uint32_t(p.handNode) * kNodeSize + kNodeMatrix;
        p.hand[0] = ReadFloat(m + 12) + a.x; p.hand[1] = ReadFloat(m + 28) + a.y; p.hand[2] = ReadFloat(m + 44) + a.z;
        p.posed = true;
    }
    Hold(ctx, p, p.weapon, p.weaponNode, a, flags, depth);
    Hold(ctx, p, p.shield, p.shieldNode, a, flags, depth);
}

// ---- what this player's own party looks like
uint32_t PartyBody(uint32_t i) {
    const uint32_t object = Mem::Read32(kParty + i * 4);
    if (!Ram(object)) return 0;
    const uint32_t handle = Mem::Read32(object + 0xF8);
    return Ram(handle) && Ram(Model(handle)) && Mem::Read32(handle) == 0 ? object : 0;     // kind 0: a playable character
}
std::vector<Actor> MyParty() {
    std::vector<Actor> out;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t object = PartyBody(i);
        if (!object) continue;
        const uint32_t handle = Mem::Read32(object + 0xF8), model = Model(handle);
        Actor a;
        a.slot = int(i); a.model = int(Mem::Read32(handle + 4)); a.variant = int(Mem::Read32(handle + 0x164)); a.worn = LookOn(handle);
        a.x = ReadFloat(object + 0x15C) + ReadFloat(object + 0x138);
        a.y = ReadFloat(object + 0x160) + ReadFloat(object + 0x13C);
        a.z = ReadFloat(object + 0x164) + ReadFloat(object + 0x140);
        a.turn = std::remainder(ReadFloat(object + 0x1A8), 6.2831853f);
        a.scale = ReadFloat(object + 0x178);
        const int32_t slot = int32_t(Mem::Read32(handle + 0x110));
        const uint32_t motion = slot >= 0 && slot < 64 ? Mem::Read32(handle + 0x10 + uint32_t(slot) * 4) : 0;
        if (Ram(motion)) {
            a.motion = ReadText(motion + 0x18, 15);
            a.motionOf = int(Mem::Read32(motion + 0xC)); a.motionFlags = int(Mem::Read32(motion + 0x70) & 7);
        }
        a.frame = ReadFloat(model + 0xB4);
        if (const uint32_t w = Mem::Read32(object + 0xFC); Ram(w) && Ram(Model(w))) { a.weapon = int(Mem::Read32(w + 4)); a.weaponVariant = int(Mem::Read32(w + 0x164)); }
        if (const uint32_t w = Mem::Read32(object + 0x100); Ram(w) && Ram(Model(w))) a.shield = int(Mem::Read32(w + 4));
        a.parts = Mem::Read32(model + 0x98);
        if (const uint32_t work = Mem::Read32(object + 0x58); Ram(work)) {
            a.maxHp = Mem::Read16(work + 0x1A); a.hp = Mem::Read16(work + 0x1C);
            a.name = PlainName(ReadText(work + 0x3CA, kNameBytes)).substr(0, 7);      // as the caravan's list has it
        }
        a.menu = FfccMenus::Open(i) || LooksOpen(i);
        const bool shown = (Mem::Read32(object + 0x60) & 1) != 0 && std::isfinite(a.x + a.y + a.z + a.frame);
        if (shown) out.push_back(std::move(a));
    }
    return out;
}

void Meet(const Scene& scene) {
    for (const Traveller& t : scene.others)
        for (const Actor& a : t.actors) {
            std::unique_ptr<Person>& p = g_people[t.id + "/" + std::to_string(a.slot)];
            if (!p) { p = std::make_unique<Person>(); p->id = t.id; p->key = t.id + "/" + std::to_string(a.slot); p->clock = double(t.time) - kBehind; }
            p->rate = t.rate;
            p->caravan = t.caravan;
            p->seen = scene.serial;
            if (!p->samples.empty() && t.time <= p->samples.back().time) continue;
            if (!p->samples.empty() && t.time - p->samples.back().time > 50) { p->samples.clear(); p->clock = double(t.time) - kBehind; }
            p->samples.push_back({t.time, a});
        }
}

// Whoever has fallen walks on as a spirit, as in the game's own multiplayer. A friend who stays close for a moment
// gets them back on their feet with half their hearts.
void Revive(CpuContext* ctx, const Scene& scene, const std::vector<Actor>& mine) {
    static int close[4] = {};
    static bool told = false;
    for (const Actor& a : mine) {
        const uint32_t object = PartyBody(uint32_t(a.slot));
        if (a.hp > 0 || a.maxHp == 0 || !object) { close[a.slot] = 0; if (a.hp > 0) told = false; continue; }
        if (int32_t(Mem::Read32(object + 0x520)) != 0) continue;             // still falling
        bool near = false;
        for (const Traveller& t : scene.others)
            for (const Actor& f : t.actors)
                near |= t.caravan == scene.caravan && f.hp > 0 && std::hypot(f.x - a.x, f.z - a.z) < 20;
        for (const Actor& f : mine) near |= f.hp > 0 && std::hypot(f.x - a.x, f.z - a.z) < 20;
        close[a.slot] = near ? close[a.slot] + 1 : 0;
        if (!told) { ShowNotice("You have fallen! A friend standing close to you can help you up.", 6); told = true; }
        if (close[a.slot] < 60) continue;
        close[a.slot] = 0;
        Call(ctx, 0x8010F5BC, {object, uint32_t(std::max(2, a.maxHp / 2)), 0});     // addHp
        Call(ctx, 0x80127838, {object, 0x22, 0, 0});                                 // changeStat: get up
    }
}

} // namespace

uint32_t FigureLoad(CpuContext* ctx, int kind, int number) { return Load(ctx, kind, number, 0, 0, false); }
bool FigureMotion(CpuContext* ctx, uint32_t body, int slot, const char* name, int kind, int number) {
    FromOurPool pool(ctx);
    return Call(ctx, kLoadAnim, {body, Text(name), uint32_t(slot), 1, uint32_t(kind), uint32_t(number), 0xFFFFFFFFu, 0}) != 0;
}
void FigureDrop(CpuContext* ctx, uint32_t& body) { Delete(ctx, body); }
void FigureLens(float (&view)[12], float (&proj)[16]) { const Lens l = Look3D(); std::copy(std::begin(l.view), std::end(l.view), view); std::copy(std::begin(l.proj), std::end(l.proj), proj); }
bool FigureOnScreen(float x, float y, float z, float& sx, float& sy, float& depth) { return Project(Look3D(), x, y, z, sx, sy, depth); }

extern uint32_t g_poseBlocks;
static size_t g_figures = 0;
void FiguresPose(CpuContext* ctx, const std::vector<Figure>& figures, uint32_t sceneFlags, float shade) {
    g_figures = figures.size();
    if (figures.empty()) return;
    OurPoses poses;
    for (const Figure& f : figures) {
        const uint32_t model = Model(f.body);
        if (!Ram(model)) continue;
        poses.Room();
        if (int32_t(Mem::Read32(f.body + 0x110)) != f.motion) { Call(ctx, kSetAnim, {f.body, uint32_t(f.motion), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0}); *f.frame = 0; }
        if (const float end = ReadFloat(model + 0xC0); end > 0 && *f.frame >= end) *f.frame = std::fmod(*f.frame, end);
        ctx->fpr[1].d = double(*f.frame);
        Call(ctx, kSetFrame, {model});
        for (uint32_t i = 0; i < 12; ++i) WriteFloat(Scratch() + kMatrixAt + i * 4, f.matrix[i]);
        Call(ctx, kSetMatrix, {model, Scratch() + kMatrixAt});
        Call(ctx, kCalcMatrix, {model});
        if (f.visible) Call(ctx, kCalcSkin, {model});
        WriteFloat(model + 0x9C, f.alpha);
        Mem::Write8(model + 0xA0, uint8_t((Mem::Read8(model + 0xA0) & ~0x20) | (f.visible ? 0x20 : 0)));
        Mem::Write32(f.body + 8, f.visible ? sceneFlags | 1u : sceneFlags & ~1u);
        WriteFloat(f.body + 0xC, f.depth);
        WriteFloat(f.body + 0x11C, shade);
        g_poseBlocks = poses.block;
    }
}

bool g_shown = false;                                    // the server knows us in some scene

// Called in every frame: who was on their feet here and is gone may only be loading. After a boss's opening the scene is loaded
// a second time, and that PC is nowhere for some seconds.
bool FriendStanding(const std::string& name) {
    using Clock = std::chrono::steady_clock;
    static std::map<std::string, Clock::time_point> stood;
    static std::string where;
    const Scene scene = Around();
    if (where != name) { where = name; stood.clear(); }
    if (scene.area.rfind(name + "/", 0) != 0) return false;
    const auto now = Clock::now();
    bool here = false;
    for (const Traveller& t : scene.others) if (t.caravan == scene.caravan) {
        if (t.fell) stood.erase(t.id); else { stood[t.id] = now; here = true; }                           // also without a body, in the opening
    }
    if (here || stood.empty()) return here;
    const View v = Look();
    if (!v.connected) return false;
    return std::any_of(stood.begin(), stood.end(), [&](const auto& s) {
        if (now - s.second > std::chrono::seconds(20)) return false;
        const auto m = std::find_if(v.members.begin(), v.members.end(), [&](const Member& x) { return x.id == s.first; });
        return m != v.members.end() ? m->online && m->out : v.me.empty();                                 // left the game, or an older server that does not say
    });
}
bool FriendHand(const std::string& id, int slot, float (&at)[3]) {
    const auto it = g_people.find(id + "/" + std::to_string(slot));
    if (it == g_people.end() || !it->second->posed) return false;
    std::copy(std::begin(it->second->hand), std::end(it->second->hand), std::begin(at));
    return true;
}
std::string SceneName() { return ReadText(kScriptName, 31); }
bool IsTown(const std::string& scene) {
    static const char* const towns[] = {"village_0", "weapon_0", "castle_0", "castle_1", "magic_0", "farm_0", "port_0", "port_1", "magmell_0", "thief_0", "thief_1"};
    return std::any_of(std::begin(towns), std::end(towns), [&](const char* t) { return scene == t; });
}

static std::string g_apart;                                // the level whose prizes we still choose, although our bodies are gone
void PeopleGone(CpuContext* ctx, bool prizesStay) {
    GhostsGone(ctx);
    g_figures = 0;
    StandsGone(ctx);
    for (auto& [key, p] : g_people) Undress(ctx, *p);
    g_people.clear();
    g_apart = prizesStay ? g_area : std::string();
    g_area.clear();
    MonstersGone(prizesStay);
    TalkGone();
}

// The scenes that tell a story put the first player of every PC on the same spot. There a friend steps aside, and also in play
// (the mail at the end of a level) while two stand inside each other and neither walks.
static void MakeRoom(Person& p, Actor& a, std::vector<std::pair<float, float>>& places) {
    const float sideX = std::cos(a.turn), sideZ = -std::sin(a.turn);
    const bool play = Mem::Read32(kShownNow) & 1;
    p.still = std::hypot(a.x - p.stoodX, a.z - p.stoodZ) < 0.2f ? p.still + 1 : 0;
    p.stoodX = a.x; p.stoodZ = a.z;
    const bool stuck = p.still > 12 && g_still > 12 && std::any_of(places.begin(), places.end(), [&](const auto& q) { return std::hypot(q.first - a.x, q.second - a.z) < 8; });
    const auto free = [&](float by) { return std::none_of(places.begin(), places.end(), [&](const auto& q) { return std::hypot(q.first - a.x - sideX * by, q.second - a.z - sideZ * by) < 11; }); };
    if (play && !stuck) p.sideGoal = 0;
    else if (!free(p.sideGoal)) for (const float by : {13.0f, -13.0f, 26.0f, -26.0f, 39.0f, -39.0f}) if (free(by)) { p.sideGoal = by; break; }
    const float pace = play ? 0.6f : 3.0f;
    p.side += std::clamp(p.sideGoal - p.side, -pace, pace);
    places.emplace_back(a.x + sideX * p.sideGoal, a.z + sideZ * p.sideGoal);
    a.x += sideX * p.side; a.z += sideZ * p.side;
}

// Whoever still arrives on a friend's spot (Places in online_scale.cpp gives most a place of their own) walks away from it in the
// first seconds. One of two always stays where they are.
static void Spread(const Scene& around, const std::vector<Actor>& mine) {
    static bool scene = true;
    static int since = 0;
    if (!(Mem::Read32(kShownNow) & 1)) { scene = true; return; }
    if (std::exchange(scene, false)) since = g_time;
    if (g_time - since > 125) return;
    int before = 0;
    bool close = false;
    for (const Traveller& t : around.others) {
        if (t.caravan != around.caravan || t.actors.empty() || t.id >= around.me) continue;
        ++before;
        for (const Actor& a : t.actors) for (const Actor& m : mine) close |= std::hypot(a.x - m.x, a.z - m.z) < 9;
    }
    if (!close) return;
    const float way = before % 2 ? 0.5f : -0.5f, turn = mine.front().turn;
    for (const Actor& m : mine) {
        const uint32_t body = PartyBody(uint32_t(m.slot));
        if (!body) continue;
        WriteFloat(body + 0x15C, ReadFloat(body + 0x15C) + std::cos(turn) * way);
        WriteFloat(body + 0x164, ReadFloat(body + 0x164) - std::sin(turn) * way);
    }
}

extern uint32_t g_poseBlocks;
void PeopleFrame(CpuContext* ctx, bool out) {
    ++g_time;
    const std::string scene = out ? SceneName() : std::string();
    static std::string before;                                         // the last level has no prizes; the story's ending follows it
    if (std::exchange(before, scene) != scene && scene == "ff44_2") Tell(Json().Set("a", g_area).Set("L", "done"));
    // Not on the world map, and not in scenes that only tell a story.
    const bool alone = scene.empty() || scene == "world" || scene == "title" || scene.rfind("ffcc_", 0) == 0 || scene.rfind("ff44", 0) == 0 || scene.rfind("farewell", 0) == 0;
    const std::vector<Actor> mine = alone ? std::vector<Actor>() : MyParty();
    const std::string area = mine.empty() ? std::string() : scene + "/" + std::to_string(Mem::Read32(kMapId));
    if (scene == "world") {
        static const std::string map = "world/0";
        g_shown = true;
        if (g_area != map) { PeopleGone(ctx); g_area = map; ShowMyself(map, g_time, {}, LocalPlayers(), LevelPlayers()); RT_LOG(RT_TAG_OS) << "online: scene " << map << std::endl; }
        else {
            static Cart told;
            const std::optional<Cart> cart = MapCart();
            const bool news = cart && (cart->stop != told.stop || cart->ship != told.ship || std::hypot(cart->x - told.x, cart->y - told.y, cart->z - told.z) > 0.5f);
            if (cart && (g_time % 25 == 0 || (news && g_time % 4 == 0))) { ShowCart(map, g_time, LocalPlayers(), LevelPlayers(), *cart); told = *cart; }
            else if (g_time % 25 == 0) ShowMyself(map, g_time, {}, LocalPlayers(), LevelPlayers());
        }
        const Scene around = Around();
        if (around.area == map && around.friends < 2) TalkApart();
        MapFrame(ctx, around, map, true);
        return;
    }
    if (area.empty()) {
        const std::string here = scene + "/" + std::to_string(Mem::Read32(kMapId));
        if (!g_area.empty()) {
            PeopleGone(ctx, !alone && g_area == here && PrizesKnown());
            if (!g_apart.empty()) { ShowMyself(g_apart, g_time, {}, LocalPlayers(), LevelPlayers()); RT_LOG(RT_TAG_OS) << "online: the players are put away, the prizes stay" << std::endl; }
        }
        if (!g_apart.empty() && g_apart == here) {
            if (g_time % 25 == 0) ShowMyself(g_apart, g_time, {}, LocalPlayers(), LevelPlayers());
            PrizesApart(Around(), g_apart);
            return;
        }
        if (!std::exchange(g_apart, std::string()).empty()) PrizesGone();
        if (std::exchange(g_shown, false)) { ShowMyself("", g_time, {}, LocalPlayers(), LevelPlayers()); MapAway(scene); return; }
        static std::string intro;                                        // the flight over the level: nobody stands there yet
        const std::string flight = scene.empty() ? std::string() : SkipArea(scene);
        if (flight != intro || (!flight.empty() && g_time % 25 == 0)) ShowMyself(flight, g_time, {}, LocalPlayers(), LevelPlayers());
        intro = flight;
        return;
    }
    g_shown = true;
    if (area != g_area && !g_area.empty()) PeopleGone(ctx);            // its last news go out before we do
    if (area != g_area || g_time % 2 == 0) ShowMyself(area, g_time, mine, int(mine.size()), LevelPlayers());
    if (area != g_area) { RT_LOG(RT_TAG_OS) << "online: scene " << area << std::endl; PeopleGone(ctx, g_apart == area); g_area = area; g_apart.clear(); g_serial = 0; return; }       // put away and back again: still the same prizes

    const Scene around = Around();
    if (around.area == area && around.serial != g_serial) { g_serial = around.serial; Meet(around); }
    if (around.area == area) Spread(around, mine);
    MapFrame(ctx, around, area, false);
    ScaleFrame(around, area, int(mine.size()));
    MonstersFrame(ctx, around, area);

    // Our calls run in the middle of the game's own frame: leave no trace in its registers.
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    TalkFrame(ctx, around, area);
    ShareTest(ctx);
    Revive(ctx, around, mine);
    const uint32_t me = PartyBody(uint32_t(mine.front().slot));
    const uint32_t myHandle = Mem::Read32(me + 0xF8), flags = Mem::Read32(myHandle + 8);
    const float shade = ReadFloat(myHandle + 0x11C);
    const Lens lens = Look3D();
    std::vector<std::pair<float, float>> places;        // where somebody stands already
    for (const Actor& a : mine) places.emplace_back(a.x, a.z);
    static std::vector<std::pair<float, float>> stood;
    bool walked = stood.size() != places.size();
    for (size_t i = 0; !walked && i < places.size(); ++i) walked = std::hypot(places[i].first - stood[i].first, places[i].second - stood[i].second) >= 0.2f;
    g_still = walked ? 0 : g_still + 1;
    stood = places;
    OurPoses poses;
    bool busy = false;
    int count = 0;
    std::vector<FriendBody> friends;
    for (auto it = g_people.begin(); it != g_people.end();) {
        Person& p = *it->second;
        if (p.seen != g_serial || ++count > kMostPeople) { Undress(ctx, p); it = g_people.erase(it); continue; }
        // The clock runs with ours and leans towards the newest update when the connection speeds up or slows down.
        const double want = double(p.samples.back().time) - kBehind;
        p.clock += double(p.rate) / kGameRate + std::clamp((want - p.clock) * 0.08, -0.5, 0.5);
        if (std::abs(want - p.clock) > 25) p.clock = want;
        Actor a = Now(p);
        MakeRoom(p, a, places);
        if (!busy) busy = Dress(ctx, p, a);
        poses.Room();
        if (p.body) Pose(ctx, p, a, lens, flags, shade, p.caravan != around.caravan && !IsTown(scene));
        g_poseBlocks = poses.block;
        if (p.caravan == around.caravan) friends.push_back({p.key, a, p.clock, p.body, p.weapon, p.shield});
        ++it;
    }
    StandsFrame(ctx, around, area, g_time, friends);
    *ctx = *registers;
}

void PeopleWaiting() {
    if (g_area.empty() || g_area.rfind("world/", 0) == 0) return;
    if (++g_time % 2 == 0) if (const std::vector<Actor> mine = MyParty(); !mine.empty()) ShowMyself(g_area, g_time, mine, int(mine.size()), LevelPlayers());
}

uint32_t g_poseBlocks = 0;             // used this game frame
bool g_named = false;                                    // in this picture already
void PeopleNoNames() { g_named = false; }
void PeopleMemory(FfccSmooth::Regions& used) {
    if ((g_people.empty() && !g_figures) || !g_stage) return;
    used.push_back(FfccSmooth::StageUsed(g_stage));
    for (uint32_t half = 0; half < 2; ++half) used.emplace_back(kPoseMemory + half * kPoseBlocks * kPoseSize, (g_poseBlocks + 1) * kPoseSize);
}

void PeopleNames(CpuContext* ctx) {
    if (std::exchange(g_named, true) || g_people.empty()) return;
    std::vector<const Person*> order;
    const Person* host = nullptr;
    for (const auto& [key, p] : g_people) if (p->visible && p->body && p->headDepth < 500) {
        order.push_back(p.get());
        if (!host && IsHost(key.substr(0, key.find('/')))) host = p.get();
    }
    if (order.empty()) return;
    std::sort(order.begin(), order.end(), [](const Person* a, const Person* b) { return a->headDepth > b->headDepth; });
    Painter painter(ctx);
    const std::string mine = Around().caravan;
    for (const Person* p : order) {
        const float far = std::clamp((500 - p->headDepth) / 150, 0.0f, 1.0f);
        const bool walks = FfccSmooth::Drawing() && !FfccSmooth::Cut() && p->posedAt == FfccSmooth::Tick() && p->wasVisible && std::hypot(p->headX - p->headWasX, p->headY - p->headWasY) < 60;
        const float back = walks ? 1 - FfccSmooth::Part() : 0, headX = p->headX - (p->headX - p->headWasX) * back, headY = p->headY - (p->headY - p->headWasY) * back;
        painter.Centered(headX, headY - 16, p->samples.back().actor.name, p->caravan == mine ? kGold : kCream, 0.6f, far * 0.95f);
        if (p == host) painter.Crown(headX - 9, headY - 30, 18, far);
    }
}

} // namespace FfccOnline

using namespace FfccOnline;

bool FfccOnlineOut();

extern "C" void online_chara_80079938(CpuContext* ctx) { PeopleFrame(ctx, FfccOnlineOut()); func_80079938(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80079938, online_chara_80079938, "online_chara_80079938");

// Both throw every model away: ours have to go first.
void FfccOnlineSceneChange(CpuContext* ctx, uint32_t name);
extern "C" void online_scene_800216e4(CpuContext* ctx) { FfccSmooth::Reset(); const CpuContext saved = *ctx; FfccMenus::CloseAll(ctx); *ctx = saved; PeopleGone(ctx); FfccOnlineSceneChange(ctx, saved.gpr[4]); *ctx = saved; func_800216E4(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800216E4, online_scene_800216e4, "online_scene_800216e4");
extern "C" void online_map_800215cc(CpuContext* ctx) { FfccSmooth::Reset(); const CpuContext saved = *ctx; PeopleGone(ctx); *ctx = saved; func_800215CC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800215CC, online_map_800215cc, "online_map_800215cc");

#endif // RECOMP_PROJECT_FFCC
