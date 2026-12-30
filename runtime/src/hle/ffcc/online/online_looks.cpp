#include "online_looks.h"

#include "../ffcc_controls.h"
#include "../ffcc_menus.h"
#include "../ffcc_rate.h"
#include "../ffcc_smooth.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "online_draw.h"
#include "online_json.h"
#include "online_menu.h"
#include "online_people.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_80075E34(CpuContext* ctx);   // CCharaPcs::CHandle::LoadModel(kind, number, variant, -, -1, 0, held)
extern "C" void func_8007435C(CpuContext* ctx);   // CCharaPcs::CHandle::LoadModelASync(kind, number, variant)

namespace FfccOnline {
namespace LooksCode {

using Mem = ::Memory;
namespace fs = std::filesystem;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt and include/ffcc.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kPartyWorks = kGameAt + 0xC5C0, kWorks = kGameAt + 0x13F0, kWorkSize = 0xC30;
constexpr uint32_t kPartySlots = kGameAt + 8 + 0x18;
constexpr uint32_t kFirst = 0x80299F60u + 0x8CC, kNext = 0x24;
constexpr uint32_t kMenuHandles = 0x802EA1C0u + 0x774;                        // CMenuPcs::m_wm.m_handles: 32 things, then the eight characters
constexpr uint32_t kWorkOf = 0x58, kBody = 0xF8, kModel = 0x168, kNumber = 4, kMotion = 0x110, kVariant = 0x164;
constexpr uint32_t kNodes = 0xA8, kNodeSize = 0xC0, kNodeName = 0x6A, kPartsShown = 0x98, kFrameNow = 0xB4;
constexpr uint32_t kLoad = 0x80075E34u, kSetAnim = 0x80075400u, kSetFrame = 0x800701ECu, kFindNode = 0x80070FC0u;
constexpr uint32_t kFirstPad = 0x80244140u + 4, kPadStep = 0x54;
constexpr uint16_t kZ = 0x10;

// How the remaster gives its characters away. Nine for the moogles' stamps, which are those of the original game, in the same groups.
// Eighteen were loot in six dungeons it added for the time after the end; the original has only the places those were made from, so here
// they are loot there, from the third cycle on. Eight were sold apart from the game and have nothing to be done for them.
struct Stamps { int number, first, count; const char* where; };
constexpr Stamps kStamps[] = {                                                // the story flags: EVsF_MOGSTAMP_A1 is 20
    {311, 20, 1, "Marr's Pass"}, {210, 21, 2, "Tipa, Fields of Fum"}, {511, 23, 2, "Alfitaria, Shella"},
    {711, 25, 3, "Jegon River, River Belle Path, Leuda"}, {323, 28, 3, "Port Tipa, Mushroom Forest, Daemon's Court"},
    {321, 31, 3, "Mt. Kilanda, Veo Lu Sluice, Selepation Cave"}, {710, 34, 3, "Goblin Wall, Lynari Desert, Conall Curach"},
    {110, 37, 3, "Cathuriges, Tida, Moschet Manor"}, {611, 40, 3, "Rebena Te Ra, Mt. Vellenge, Mag Mell"}};
struct Loot { int stage; const char* where; std::initializer_list<int> numbers; };
const Loot kLoot[] = {                                                        // the scripts' numbers for the levels
    {1, "Goblin Wall", {111, 121, 330, 410, 510, 810, 821}}, {2, "the Mine of Cathuriges", {310}}, {6, "Mt. Kilanda", {340}},
    {10, "the Lynari Desert", {322}}, {11, "Conall Curach", {324}}, {12, "Rebena Te Ra", {120, 211, 320, 350, 610, 720, 820}}};
constexpr uint32_t kStoryFlags = kGameAt + 8 + 0x10CC, kStageNow = kGameAt + 8 + 0x13CC, kCycles = kGameAt + 8 + 0x28;

struct Mimic { int number; const char* name; };
constexpr Mimic kMimics[] = {
    {110, "Andy"}, {111, "Jake"}, {120, "Hurdy"}, {121, "Gurdy"}, {130, "Leo"}, {140, "Layle"}, {150, "Yuri"},
    {210, "Sheula"}, {211, "Lulie"}, {220, "Chelinka"},
    {310, "Rolf Wood"}, {311, "Lyne Dott"}, {320, "Sol Racht"}, {321, "Ent Dalace"}, {322, "Alan Gyle"}, {323, "Genk Wauck"},
    {324, "Donny Myrce"}, {330, "Tristan"}, {340, "Knocfelna"}, {350, "Black Knight"}, {410, "Leuts Royce"},
    {510, "Amidatty"}, {511, "Bessamzan"}, {610, "Leonamiel"}, {611, "Yufina"},
    {710, "Dow Hatty"}, {711, "Dah Yis"}, {720, "Bal Dat"}, {810, "Hana Kohl"}, {820, "Princess Fiona"}, {821, "Fiona"},
    {830, "Sherlotta"}, {840, "Bel Dat"}, {850, "Mira"}, {860, "Chime"}};
constexpr const char* kPeoples[] = {"Clavat", "Lilty", "Yuke", "Selkie"};

bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
int16_t Short(uint32_t a) { return int16_t(Mem::Read16(a)); }

// ---- what is there, and who wears what
fs::path Folder() { return RuntimeConfigFile::ApplicationDataDirectory(); }
bool Whole(const fs::path& file, const char* kind) {            // the game would never come back from a file that was cut off
    std::ifstream f(file, std::ios::binary);
    uint8_t head[16];
    if (!f.read(reinterpret_cast<char*>(head), 16) || std::memcmp(head, kind, 4) != 0) return false;
    const uint64_t size = uint64_t(head[4]) << 24 | uint64_t(head[5]) << 16 | uint64_t(head[6]) << 8 | head[7];
    std::error_code ec;
    return fs::file_size(file, ec) >= 16 + size && !ec;
}
const std::set<int>& There() {
    static const std::set<int> all = [] {
        std::set<int> out;
        std::error_code ec;
        if (!fs::is_directory(Folder() / "looks", ec)) return out;
        for (int n = 100; n < 900; ++n) {
            const std::string name = "c" + std::to_string(n);
            const fs::path files = Folder() / "looks" / "dvd" / "char" / "pc" / name;
            if (!fs::is_directory(files, ec)) continue;
            if (Whole(files / (name + "_root.chm"), "CHM ") && Whole(files / (name + "_root.tex"), "TEX ") && Whole(files / (name + "_root.chd"), "CHD ")) out.insert(n);
            else RT_LOG(RT_TAG_OS) << "looks: the files of " << name << " are damaged, left out" << std::endl;
        }
        return out;
    }();
    return all;
}
std::map<std::string, int>& Worn() {
    static std::map<std::string, int> all = [] {
        std::ifstream f(Folder() / "looks.json", std::ios::binary);
        Json j;
        return Json::Parse(std::string(std::istreambuf_iterator<char>(f), {}), j) ? j.Numbers() : std::map<std::string, int>();
    }();
    return all;
}
void Keep() {
    Json j = Json().Set("", 0);
    for (const auto& [who, number] : Worn()) if (number) j.Set(who.c_str(), number);
    const fs::path file = Folder() / "looks.json", fresh = Folder() / "looks.json.new";
    { std::ofstream f(fresh, std::ios::binary); f << j.Dump(); if (!f.flush()) return; }
    std::error_code ec;
    fs::rename(fresh, file, ec);
}
std::string Name(uint32_t work) {
    std::string s;
    for (uint32_t i = 0; i < kNameBytes; ++i) if (const char c = char(Mem::Read8(work + 0x3CA + i)); c) s += c; else break;
    return s;
}
int OwnModel(uint32_t work) { return Short(work + 0x3E0) * 200 + 100 + Short(work + 0x3E2) * 100 + Short(work + 0x3E4); }
std::string Who(uint32_t work) {
    const std::string name = Name(work);
    return ToHex(reinterpret_cast<const uint8_t*>(name.data()), name.size()) + "/" + std::to_string(OwnModel(work));
}
int WornBy(uint32_t work) {
    const auto it = Worn().find(Who(work));
    return it != Worn().end() && LookThere(it->second) ? it->second : 0;
}

// ---- the crystals: once found, they are there for everybody on this PC
bool Flag(int i) { return (Mem::Read8(kStoryFlags + uint32_t(i / 8)) >> (i % 8) & 1) != 0; }
int StampsOf(const Stamps& s) { int n = 0; for (int i = 0; i < s.count; ++i) n += Flag(s.first + i); return n; }
std::string Crystal(int number) { return "crystal/" + std::to_string(number); }
bool Open(int number) {
    if (Worn().count(Crystal(number))) return true;
    for (const Stamps& s : kStamps) if (s.number == number) return false;
    for (const Loot& l : kLoot) if (std::find(l.numbers.begin(), l.numbers.end(), number) != l.numbers.end()) return false;
    return true;
}
std::array<std::string, 2> HowTo(int number) {
    for (const Stamps& s : kStamps) if (s.number == number) return {"Mog stamps: " + std::to_string(StampsOf(s)) + " of " + std::to_string(s.count), s.where};
    for (const Loot& l : kLoot) if (std::find(l.numbers.begin(), l.numbers.end(), number) != l.numbers.end())
        return {std::string("Loot from ") + l.where, "in its third cycle or later"};
    return {};
}
void Find(const std::vector<int>& numbers) {
    std::string names;
    for (const int number : numbers) for (const Mimic& m : kMimics) if (m.number == number) {
        Worn()[Crystal(number)] = 1;
        names += (names.empty() ? "" : ", ") + std::string(m.name);
        RT_LOG(RT_TAG_OS) << "looks: found the crystal of " << m.name << std::endl;
    }
    if (names.empty()) return;
    Keep();
    ShowNotice((numbers.size() > 1 ? "Memory crystals: " : "Memory crystal: ") + names + ". Wear it under Looks.", 8);
}
void CountStamps() {
    std::vector<int> full;
    for (const Stamps& s : kStamps) if (LookThere(s.number) && !Open(s.number) && StampsOf(s) == s.count) full.push_back(s.number);
    Find(full);
}

// ---- a character is loaded: whose is it?
std::map<uint32_t, int> g_on;           // handle -> what it shows instead
uint32_t WorkOf(uint32_t handle) {
    for (uint32_t i = 0; i < 4; ++i)
        if (const uint32_t o = Mem::Read32(kParty + i * 4); Valid(o) && Mem::Read32(o + kBody) == handle) return Mem::Read32(o + kWorkOf);
    for (uint32_t i = 0; i < 8; ++i) if (Mem::Read32(kMenuHandles + (0x20 + i) * 4) == handle) return kWorks + i * kWorkSize;
    if (Mem::Read32(kMenuHandles) == handle) return Mem::Read32(kPartyWorks);
    return 0;
}
int Instead(uint32_t handle, uint32_t kind, uint32_t number) {
    if (kind != 0 || There().empty() || number < 100 || number >= 900 || number % 100 > 3) return 0;
    const uint32_t work = WorkOf(handle);
    return Valid(work) && uint32_t(OwnModel(work)) == number ? WornBy(work) : 0;
}

uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}

// ---- the bones' places. A movement brings the distances between the bones along, those of the people it was made for: a Lilty that
// moves like a Yuke would be as tall as one. They never change within a people, so the model's own take their place.
constexpr uint32_t kData = 0xA4, kNodeWorld = 0x6C, kNodeMotion = 0x9C, kNodeParent = 0x68;
constexpr float kHips[] = {9.24f, 9.05f, 5.05f, 5.05f, 10.45f, 10.45f, 9.24f, 9.05f};      // how high they are, standing, by people and gender
std::map<uint32_t, int> g_moves_like;   // handle -> the model whose movements it has

struct Place {                          // a matrix as the game has them: three rows of four
    float m[3][4];
    static Place At(uint32_t a) {
        Place p;
        for (uint32_t i = 0; i < 12; ++i) { const uint32_t v = Mem::Read32(a + i * 4); std::memcpy(&p.m[i / 4][i % 4], &v, 4); }
        return p;
    }
    void To(uint32_t a) const { for (uint32_t i = 0; i < 12; ++i) { uint32_t v; std::memcpy(&v, &m[i / 4][i % 4], 4); Mem::Write32(a + i * 4, v); } }
    Place operator*(const Place& b) const {
        Place r;
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j)
            r.m[i][j] = m[i][0] * b.m[0][j] + m[i][1] * b.m[1][j] + m[i][2] * b.m[2][j] + (j == 3 ? m[i][3] : 0);
        return r;
    }
    bool Back(Place& r) const {         // the way back
        const auto c = [&](int a, int b, int x, int y) { return m[a][x] * m[b][y] - m[a][y] * m[b][x]; };
        const float d = m[0][0] * c(1, 2, 1, 2) - m[0][1] * c(1, 2, 0, 2) + m[0][2] * c(1, 2, 0, 1);
        if (!(std::abs(d) > 1e-12f)) return false;
        r = {{{c(1, 2, 1, 2) / d, -c(0, 2, 1, 2) / d, c(0, 1, 1, 2) / d, 0}, {-c(1, 2, 0, 2) / d, c(0, 2, 0, 2) / d, -c(0, 1, 0, 2) / d, 0},
              {c(1, 2, 0, 1) / d, -c(0, 2, 0, 1) / d, c(0, 1, 0, 1) / d, 0}}};
        for (auto& row : r.m) row[3] = -(row[0] * m[0][3] + row[1] * m[1][3] + row[2] * m[2][3]);
        return true;
    }
};

// ---- another look for somebody who is already there. Bones are known by number, and every model has its own.
void Redress(CpuContext* ctx, uint32_t object) {
    const uint32_t handle = Mem::Read32(object + kBody);
    if (!Valid(handle) || Mem::Read32(handle) != 0 || !Valid(Mem::Read32(handle + kModel))) return;
    const uint32_t old = Mem::Read32(handle + kModel), nodes = Mem::Read32(old + kNodes);
    struct Bone { uint32_t at; bool wide; std::string name; };
    std::vector<Bone> bones;
    const auto note = [&](uint32_t at, bool wide) {
        const int n = wide ? int32_t(Mem::Read32(at)) : Short(at);
        if (n < 0 || n > 255 || !Valid(nodes)) return;
        const uint32_t data = Mem::Read32(nodes + uint32_t(n) * kNodeSize);
        std::string name;
        for (uint32_t i = 0; i < 15 && Valid(data); ++i) if (const char c = char(Mem::Read8(data + kNodeName + i)); c) name += c; else break;
        bones.push_back({at, wide, name});
    };
    note(object + 0xEA, false); note(object + 0xEC, false);                             // weapon and shield
    for (uint32_t i = 0; i < 8; ++i) { note(object + 0x1E0 + i * 0x30 + 0x24, true); note(object + 0x360 + i * 0x28 + 0x18, true); }     // where it hits and is hit
    uint32_t o = Mem::Read32(kFirst + kNext);
    for (int i = 0; i < 600 && Valid(o) && o != kFirst; ++i, o = Mem::Read32(o + kNext)) {
        if (o < 0x802AC040u || o >= 0x802CA8E0u + 0x1D000) continue;                    // only what has a place in the world
        if (Mem::Read32(o + 0x18C) == object) note(o + 0x190, true);                    // tied to it
        if (Mem::Read32(o + 0x4AC) == object) note(o + 0xF4, false);                    // looks at it
    }
    const uint32_t shown = Mem::Read32(old + kPartsShown), frame = Mem::Read32(old + kFrameNow), motion = Mem::Read32(handle + kMotion);
    Call(ctx, kLoad, {handle, 0, Mem::Read32(handle + kNumber), Mem::Read32(handle + kVariant), 0, 0xFFFFFFFFu, 0, 0});
    const uint32_t model = Mem::Read32(handle + kModel);
    if (!Valid(model)) return;
    for (const Bone& b : bones) {
        PutString(Scratch() + 0x5600, b.name, 16);
        const uint32_t n = Call(ctx, kFindNode, {model, Scratch() + 0x5600});
        if (b.wide) Mem::Write32(b.at, int32_t(n) < 0 ? 0 : n); else Mem::Write16(b.at, uint16_t(n));
    }
    Mem::Write32(model + kPartsShown, shown);
    if (int32_t(motion) < 0 || motion > 63 || !Valid(Mem::Read32(handle + 0x10 + motion * 4))) return;
    Call(ctx, kSetAnim, {handle, motion, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 1});         // no blending from the rest pose, and although it is the same motion
    float f;
    std::memcpy(&f, &frame, 4);
    ctx->fpr[1].d = double(f);
    Call(ctx, kSetFrame, {model});
}

// ---- the page: one player at a time, with their character beside it
struct Entry { int number; std::string name, people; };
struct {
    bool open = false;
    uint32_t player = 0;
    std::string who;
    int cursor = 0, before = 0, still = 0, heldFor = 0;
    int sound = 0;
    std::vector<Entry> list;
} g_page;
std::array<uint16_t, 4> g_held{};
std::array<bool, 4> g_letGo{};
std::array<bool, 4> g_due{};                    // to be dressed anew as soon as the world moves
int g_moves = 0;                                // for so many frames it does, page or not: bodies are bent into shape by what moves them
constexpr int kRows = 10;

uint32_t PlayersWork(uint32_t i) {
    const uint32_t work = Mem::Read32(kPartyWorks + i * 4);
    if (Valid(work) && Mem::Read32(work + 0x3A4) != 0) return work;
    const uint32_t slot = Mem::Read32(kPartySlots + i * 4);
    return slot < 8 && Mem::Read32(kWorks + slot * kWorkSize + 0x3A4) != 0 ? kWorks + slot * kWorkSize : 0;
}
uint32_t Pad(uint32_t i) { return kFirstPad + i * kPadStep; }
uint16_t Held(uint32_t i) {
    const int8_t y = int8_t(Mem::Read8(Pad(i) + 0x15));
    return uint16_t(Mem::Read16(Pad(i)) | (y < -40 ? kDown : y > 40 ? kUp : 0));
}
void PadOff(uint32_t i) {
    for (const uint32_t pad : {Pad(i), Pad(i) + 4 * kPadStep}) for (uint32_t at = 0; at < 0x34; at += 2) Mem::Write16(pad + at, 0);
}
void Wear(uint32_t work, int number) {
    if (WornBy(work) == number) return;
    if (number) Worn()[Who(work)] = number; else Worn().erase(Who(work));
    g_due[g_page.player] = true;
    g_moves = 4;
}
void Shut(int sound) { g_page.open = false; g_letGo[g_page.player] = true; g_page.sound = sound; }

void Input(uint16_t p) {
    const uint32_t work = PlayersWork(g_page.player);
    if (!work || Who(work) != g_page.who) { Shut(0); return; }
    const int n = int(g_page.list.size());
    if (p & (kUp | kDown | kLeft | kRight | kTriggerL | kTriggerR)) {
        if (p & (kUp | kDown)) g_page.cursor = (g_page.cursor + (p & kDown ? 1 : n - 1)) % n;
        else g_page.cursor = std::clamp(g_page.cursor + (p & (kRight | kTriggerR) ? kRows - 1 : 1 - kRows), 0, n - 1);
        g_page.still = 0; g_page.sound = 1;
    } else if (++g_page.still == 6) { const int number = g_page.list[size_t(g_page.cursor)].number; Wear(work, Open(number) ? number : g_page.before); }
    if ((p & kA) && !Open(g_page.list[size_t(g_page.cursor)].number)) g_page.sound = 4;
    else if (p & kA) { Wear(work, g_page.list[size_t(g_page.cursor)].number); Keep(); Shut(2); }
    else if (p & (kB | kStart | kZ)) { Wear(work, g_page.before); Shut(3); }
}

} // namespace LooksCode

bool LooksThere() { return !LooksCode::There().empty(); }
bool LookThere(int number) { return LooksCode::There().count(number) != 0; }
int LookOn(uint32_t body) { const auto it = LooksCode::g_on.find(body); return it == LooksCode::g_on.end() ? 0 : it->second; }
void LookMoves(uint32_t body, int as) { LooksCode::g_moves_like[body] = as; }

void LooksFit(uint32_t model) {
    using namespace LooksCode;
    if (g_moves_like.empty()) return;
    const auto it = std::find_if(g_moves_like.begin(), g_moves_like.end(), [&](const auto& b) { return Mem::Read32(b.first + kModel) == model; });
    if (it == g_moves_like.end() || it->second < 100 || it->second >= 900) return;
    const uint32_t nodes = Mem::Read32(model + kNodes), count = Mem::Read32(Mem::Read32(model + kData) + 8);
    if (count == 0 || count > 255) return;
    struct Bone { Place was, back, now; bool ok; };
    static std::vector<Bone> bones;
    bones.assign(count, {});
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t node = nodes + i * kNodeSize, data = Mem::Read32(node);
        const int parent = Short(data + kNodeParent);
        char name[17] = {};
        for (uint32_t c = 0; c < 16; ++c) name[c] = char(Mem::Read8(data + kNodeName + c));
        Bone& b = bones[i];
        b.was = b.now = Place::At(node + kNodeWorld);
        b.ok = b.was.Back(b.back);
        const std::string_view n = name;
        if (parent < 0 || parent >= int(i) || !bones[size_t(parent)].ok || n == "kage" || n == "obj") continue;      // the shadow stays on the ground, and so does a Yuke's helper
        const Bone& up = bones[size_t(parent)];
        Place own = up.back * b.was;
        const Place rest = Place::At(data);
        const auto scaled = [](uint32_t motion) { return motion != 0 && (Mem::Read32(motion + 0x14) >> 31) != 0; };
        if (n == "chr_sk") {
            const float theirs = kHips[it->second / 100 - 1], mine = rest.m[1][3], y = own.m[1][3];
            own.m[1][3] = y > theirs ? y - theirs + mine : y > 0 ? y * mine / theirs : y;
        } else if (!n.starts_with("l_item") && n != "r_item" && !scaled(Mem::Read32(nodes + uint32_t(parent) * kNodeSize + kNodeMotion)))
            for (int r = 0; r < 3; ++r) own.m[r][3] = rest.m[r][3];
        b.now = up.now * own;
        b.now.To(node + kNodeWorld);
    }
}

void LooksLoot() {
    using namespace LooksCode;
    const int stage = Short(kStageNow);
    if (!LooksThere() || stage < 0 || stage > 14 || int32_t(Mem::Read32(kCycles + uint32_t(stage) * 4)) < 2) return;
    std::vector<int> left;
    for (const Loot& l : kLoot) if (l.stage == stage) for (const int n : l.numbers) if (LookThere(n) && !Open(n)) left.push_back(n);
    static std::mt19937 dice{std::random_device{}()};
    if (!left.empty()) Find({left[dice() % left.size()]});
}

bool LooksOpen() { return LooksCode::g_page.open; }
bool LooksOpen(uint32_t player) { return LooksOpen() && LooksCode::g_page.player == player; }
bool LooksHold() { return LooksOpen() && LooksCode::g_moves <= 0; }

void LooksOpen(CpuContext* ctx, uint32_t player) {
    using namespace LooksCode;
    const uint32_t work = PlayersWork(player);
    if (!work || !LooksThere()) { PlaySound(ctx, 4); return; }
    g_page = {};
    g_page.open = true; g_page.player = player; g_page.who = Who(work); g_page.before = WornBy(work); g_page.sound = 2;
    const int own = OwnModel(work), fifth = own / 100 * 100 + 4;
    g_page.list.push_back({0, "Own look", ""});
    if (LookThere(fifth)) g_page.list.push_back({fifth, "New look", kPeoples[(own / 100 - 1) / 2]});
    for (const Mimic& m : kMimics) if (LookThere(m.number)) g_page.list.push_back({m.number, m.name, kPeoples[(m.number / 100 - 1) / 2]});
    for (size_t i = 0; i < g_page.list.size(); ++i) if (g_page.list[i].number == g_page.before) g_page.cursor = int(i);
    FfccMenus::Close(player);
}

void LooksPads(CpuContext* ctx, bool map, bool options) {
    using namespace LooksCode;
    if (!LooksThere()) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    if (g_moves > 0 && !FfccMenus::Paused()) --g_moves;
    static int clock = 0;
    if (++clock % 32 == 0 && PlayersWork(0)) CountStamps();
    for (uint32_t i = 0; i < 4; ++i) {
        const uint16_t held = Held(i), down = uint16_t(held & ~std::exchange(g_held[i], held));
        if (g_letGo[i]) { if (held) PadOff(i); else g_letGo[i] = false; continue; }
        if (g_page.open && g_page.player == i) {
            g_page.heldFor = held && !down ? g_page.heldFor + 1 : 0;
            Input(uint16_t(down | (g_page.heldFor > 8 && g_page.heldFor % 3 == 0 ? held & (kUp | kDown) : 0)));
            PadOff(i);
        } else if (!g_page.open && (down & kZ) && !(i == 0 && options) && (FfccMenus::Open(i) || (i == 0 && map))) {
            LooksOpen(ctx, i);
            PadOff(i);
        }
        if (!g_due[i] || FfccMenus::Paused()) continue;
        g_due[i] = false;
        if (const uint32_t o = Mem::Read32(kParty + i * 4); !map && Valid(o)) Redress(ctx, o);
    }
    *ctx = *registers;
}

void LooksDraw(CpuContext* ctx, bool options) {
    using namespace LooksCode;
    if (g_page.sound && !FfccSmooth::Drawing()) PlaySound(ctx, std::exchange(g_page.sound, 0));
    const bool invite = !options && FfccMenus::AnyOpen() && LooksThere();
    if (!g_page.open && !invite) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);                 // the game leaves its font in another mode; measure in ours
    if (!g_page.open) {
        const std::string words = FfccControls::Hint("Z: Looks", -1);
        const float w = p.Width(words, 0.6f) + 20;
        p.Shade(320 - w / 2, 426, w, 20, 0.6f);
        p.Line(320, 436, words, kCream, 0.6f, 0.5f);
        return;
    }
    // Only our own shapes: the menus' artwork is not loaded in a level.
    constexpr float left = 20, top = 52, wide = 236, row = 24;
    const int n = int(g_page.list.size()), first = std::clamp(g_page.cursor - kRows / 2, 0, std::max(0, n - kRows));
    p.Shade(left, top, wide, 344, 0.8f);
    p.Line(left + 14, top + 20, "Looks", kGold, 0.95f);
    for (int i = first; i < std::min(n, first + kRows); ++i) {
        const float y = top + 52 + float(i - first) * row;
        const bool here = i == g_page.cursor;
        if (here) p.Shade(left + 6, y - 11, wide - 12, 22, 0.6f);
        const bool open = Open(g_page.list[size_t(i)].number);
        p.Line(left + 14, y, g_page.list[size_t(i)].name, !open ? kGrey : here ? kGold : kCream, 0.75f);
        p.Line(left + wide - 14, y, g_page.list[size_t(i)].people, kGrey, 0.6f, 1);
    }
    p.Line(left + wide - 14, top + 20, std::to_string(g_page.cursor + 1) + "/" + std::to_string(n), kGrey, 0.6f, 1);
    const int number = g_page.list[size_t(g_page.cursor)].number;
    const bool open = Open(number);
    if (!open) {
        const auto how = HowTo(number);
        for (int i = 0; i < 2; ++i) p.Line(left + wide / 2, top + 290 + float(i) * 17, how[size_t(i)], kCream, std::min(0.6f, 0.6f * (wide - 16) / std::max(1.0f, p.Width(how[size_t(i)], 0.6f))), 0.5f);
    }
    const std::string words = FfccControls::Hint(open ? "A: Wear it   B: Back" : "B: Back", int(g_page.player));
    p.Line(left + wide / 2, top + 328, words, kGold, std::min(0.65f, 0.65f * (wide - 20) / std::max(1.0f, p.Width(words, 0.65f))), 0.5f);
}

} // namespace FfccOnline

// The model is another one, but everything else goes on as for the character's own: its movements above all.
extern "C" void looks_load_80075e34(CpuContext* ctx) {
    using namespace FfccOnline::LooksCode;
    const uint32_t handle = ctx->gpr[3], number = ctx->gpr[5];
    g_on.erase(handle); g_moves_like.erase(handle);
    const int other = Instead(handle, ctx->gpr[4], number);
    if (!other) { func_80075E34(ctx); return; }
    const auto asked = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[5] = uint32_t(other); ctx->gpr[6] = 0;
    func_80075E34(ctx);
    if (!Valid(::Memory::Read32(handle + kModel))) { *ctx = *asked; func_80075E34(ctx); return; }
    ::Memory::Write32(handle + kNumber, number); ::Memory::Write32(handle + kVariant, asked->gpr[6]);
    g_on[handle] = other; g_moves_like[handle] = int(number);
    RT_LOG(RT_TAG_OS) << "looks: " << number << " as " << other << std::endl;
}
REGISTER_NATIVE_FUNCTION_AS(0x80075E34, looks_load_80075e34, "looks_load_80075e34");

// The world map's and the camp's characters. These move like the people they belong to: the pages load that by the number.
extern "C" void looks_later_8007435c(CpuContext* ctx) {
    using namespace FfccOnline::LooksCode;
    if (const int other = Instead(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5])) ctx->gpr[5] = uint32_t(other);
    func_8007435C(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8007435C, looks_later_8007435c, "looks_later_8007435c");

#endif // RECOMP_PROJECT_FFCC
