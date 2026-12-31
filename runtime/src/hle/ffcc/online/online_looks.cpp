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
// they are loot there, from the third cycle on. Eight were sold apart from the game; here they are for those who have finished it.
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
constexpr int kAfterTheEnd[] = {130, 140, 150, 220, 830, 840, 850, 860};
constexpr const char* kEnding = "ff44_2";                                     // the scene after the last fight; the story itself keeps no note of it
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
bool g_damaged = false;                 // the file as it is now cannot be read
std::map<std::string, int>& Worn() {
    static std::map<std::string, int> all = [] {
        const auto read = [](const char* name, Json& j) {
            std::ifstream f(Folder() / name, std::ios::binary);
            return Json::Parse(std::string(std::istreambuf_iterator<char>(f), {}), j);
        };
        Json j;
        std::error_code ec;
        if (read("looks.json", j) || !fs::exists(Folder() / "looks.json", ec)) return j.Numbers();
        g_damaged = true;                // the crystals in it are hard to come by: the one before has nearly all of them
        const bool before = read("looks.json.old", j);
        RT_LOG(RT_TAG_OS) << "looks: looks.json is damaged, " << (before ? "the one before counts" : "and there is none from before") << std::endl;
        return before ? j.Numbers() : std::map<std::string, int>();
    }();
    return all;
}
void Keep() {
    Json j = Json().Set("", 0);
    for (const auto& [who, number] : Worn()) if (number) j.Set(who.c_str(), number);
    const fs::path file = Folder() / "looks.json", fresh = Folder() / "looks.json.new";
    { std::ofstream f(fresh, std::ios::binary); f << j.Dump(); if (!f.flush()) return; }
    std::error_code ec;
    if (g_damaged) fs::rename(file, Folder() / "looks.json.damaged", ec);
    else fs::copy_file(file, Folder() / "looks.json.old", fs::copy_options::overwrite_existing, ec);
    g_damaged = false;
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
    return std::find(std::begin(kAfterTheEnd), std::end(kAfterTheEnd), number) == std::end(kAfterTheEnd);
}
std::array<std::string, 2> HowTo(int number) {
    for (const Stamps& s : kStamps) if (s.number == number) return {"Mog stamps: " + std::to_string(StampsOf(s)) + " of " + std::to_string(s.count), s.where};
    for (const Loot& l : kLoot) if (std::find(l.numbers.begin(), l.numbers.end(), number) != l.numbers.end())
        return {std::string("Loot from ") + l.where, "in its third cycle or later"};
    return {"Finish the game", "with any caravan"};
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
    ShowNotice((numbers.size() > 1 ? "Memory crystals: " : "Memory crystal: ") + names + (numbers.size() > 1 ? "" : ". A moogle in its nest lets you mimic them."), 8);
}
uint32_t PlayersWork(uint32_t i);
void Reached() {
    std::vector<int> full;
    if (SceneName() == kEnding) for (const int n : kAfterTheEnd) if (LookThere(n) && !Open(n)) full.push_back(n);
    if (PlayersWork(0)) for (const Stamps& s : kStamps) if (LookThere(s.number) && !Open(s.number) && StampsOf(s) == s.count) full.push_back(s.number);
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
struct Entry { int number; std::string name; int people; };
struct {
    bool open = false;
    uint32_t player = 0;
    std::string who;
    int cursor = 0, before = 0, still = 0, heldFor = 0, own = 0;
    bool tribes = false;                        // in the peoples' order, not by name
    int sound = 0;
    std::vector<Entry> list;
} g_page;
std::array<uint16_t, 4> g_held{};
std::array<bool, 4> g_letGo{};
std::array<bool, 4> g_due{};                    // to be dressed anew as soon as the world moves
int g_moves = 0;                                // for so many frames it does, page or not: bodies are bent into shape by what moves them
constexpr int kAcross = 3, kCards = 6;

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
void Wear(uint32_t player, uint32_t work, int number) {
    if (WornBy(work) == number) return;
    if (number) Worn()[Who(work)] = number; else Worn().erase(Who(work));
    g_due[player] = true;
    g_moves = 4;
}
void Shut(int sound) { g_page.open = false; g_letGo[g_page.player] = true; g_page.sound = sound; }

void Sort() {                                   // the player's own come first, whatever the order
    const int here = g_page.list.empty() ? g_page.before : g_page.list[size_t(g_page.cursor)].number;
    std::stable_sort(g_page.list.begin(), g_page.list.end(), [](const Entry& a, const Entry& b) {
        const auto rank = [](const Entry& e) { return e.number == 0 ? 0 : e.number % 100 == 4 ? 1 : 2; };
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        return g_page.tribes ? a.number < b.number : a.name < b.name;
    });
    for (size_t i = 0; i < g_page.list.size(); ++i) if (g_page.list[i].number == here) g_page.cursor = int(i);
}

void Input(uint16_t p) {
    const uint32_t work = PlayersWork(g_page.player);
    if (!work || Who(work) != g_page.who) { Shut(0); return; }
    const int n = int(g_page.list.size()), pages = (n + kCards - 1) / kCards;
    if (p & kY) { g_page.tribes = !g_page.tribes; Sort(); g_page.still = 0; g_page.sound = 1; }
    else if (p & (kUp | kDown | kLeft | kRight | kTriggerL | kTriggerR)) {
        int page = g_page.cursor / kCards, row = g_page.cursor % kCards / kAcross, column = g_page.cursor % kAcross;
        if (p & (kUp | kDown)) row ^= 1;
        else if (p & (kTriggerL | kTriggerR)) page += p & kTriggerR ? 1 : -1;
        else if (column += p & kRight ? 1 : -1; column < 0 || column >= kAcross) { page += column < 0 ? -1 : 1; column = column < 0 ? kAcross - 1 : 0; }
        g_page.cursor = std::min((page + pages) % pages * kCards + row * kAcross + column, n - 1);
        g_page.still = 0; g_page.sound = 1;
    } else if (++g_page.still == 6) { const int number = g_page.list[size_t(g_page.cursor)].number; Wear(g_page.player, work, Open(number) ? number : g_page.before); }
    if ((p & kA) && !Open(g_page.list[size_t(g_page.cursor)].number)) g_page.sound = 4;
    else if (p & kA) { Wear(g_page.player, work, g_page.list[size_t(g_page.cursor)].number); Keep(); Shut(2); }
    else if (p & (kB | kStart | kZ)) { Wear(g_page.player, work, g_page.before); Shut(3); }
}

// ---- the remaster's pictures for the page, which looks.py has put into tiles already
constexpr uint32_t kSheetBytes = 1024 * 1024 * 4;
uint32_t Sheet(CpuContext* ctx, int which) {     // a CTexture; 0 without the file
    static int state = 0;
    const uint32_t data = Scratch() - 0x1000000u, texture = Scratch() + 0x7000;
    if (state == 0) {
        state = -1;
        std::ifstream f(Folder() / "looks" / "window.bin", std::ios::binary);
        std::vector<char> all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (all.size() == 8 + 2 * kSheetBytes && std::memcmp(all.data(), "MIMICUI1", 8) == 0 && Mem::Contains(data, 2 * kSheetBytes)) {
            for (uint32_t i = 0; i < 2 * kSheetBytes; i += 4) {
                const auto* b = reinterpret_cast<const uint8_t*>(all.data()) + 8 + i;
                Mem::Write32(data + i, uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]);
            }
            for (uint32_t s = 0; s < 2; ++s) {
                const uint32_t t = texture + s * 0x100;
                for (uint32_t i = 0; i < 0x100; i += 4) Mem::Write32(t + i, 0);
                Mem::Write32(t + 0x60, 6); Mem::Write32(t + 0x64, 1024); Mem::Write32(t + 0x68, 1024);      // format, size
                Mem::Write16(t + 0x72, 0xFFFF); Mem::Write8(t + 0x74, 1); Mem::Write32(t + 0x78, data + s * kSheetBytes);
                ctx->gpr[8] = 0; ctx->gpr[9] = 0; ctx->gpr[10] = 0;
                Call(ctx, 0x801A3D9C, {t + 0x28, data + s * kSheetBytes, 1024, 1024, 6, 0, 0, 0});
            }
            state = 1;
        }
    }
    return state > 0 ? texture + uint32_t(which) * 0x100 : 0;
}
int FaceOf(int number, int own) {               // its place on the second sheet
    if (number == 0) return (own / 100 - 1) * 4 + own % 100 % 4;
    if (number % 100 == 4) return 32 + number / 100 - 1;
    for (size_t i = 0; i < std::size(kMimics); ++i) if (kMimics[i].number == number) return 40 + int(i);
    return 0;
}
bool Known(int number) {                        // their name is no secret any more
    for (const Stamps& s : kStamps) if (s.number == number) for (int i = 0; i < s.count; ++i) if (Flag(s.first + i)) return true;
    return Open(number);
}

// ---- what the moogles ask. One line more, and the scripts must not notice: they get the answer as if it was not there.
struct Question { int text, choices, line; };    // how many answers it has, and before which of them ours goes
constexpr Question kQuestions[] = {{5, 4, 2}, {26, 3, 2}, {27, 2, 1}, {67, 3, 1}, {68, 2, 1}, {69, 4, 2}, {70, 3, 1}};
constexpr int kMatched = 23, kOnlyOne = 72;      // what they say to a complete set of stamps; the next page is ours
// The marks in the texts: FF and a number, in the Japanese version only the number. There a letter's second byte can look like one.
#if FFCC_JAPAN
constexpr const char *kLine = "\xA0", *kEnd = "\xA1", *kList = "\xA7";
constexpr const char* kCrystal = "\xC4"                       // "And a memory crystal for you, too, kupo! If you want to mimic, come ask me, kupo!"
    "\x82\xBB\x82\xEA\x82\xC6\xD2\x83\x81\x83\x82\x83\x8A\x81\x5B\x83\x4E\x83\x8A\x83\x58\x83\x5E\x83\x8B\xB3\x82\xE0\xA0\x82\xA0\x82\xB0\x82\xE9\x83\x4E\x83\x7C\x81\x49\xA0"
    "\x82\xE0\x82\xCC\x82\xDC\x82\xCB\x82\xB5\x82\xBD\x82\xA2\x82\xC6\x82\xAB\x82\xCD\xA0\x82\xB1\x82\xA6\x82\xF0\x82\xA9\x82\xAF\x82\xC4\x83\x4E\x83\x7C\x81\x49";
#else
constexpr const char *kLine = "\xFF\xA0", *kEnd = "\xFF\xA1", *kList = "\xFF\xA7";
constexpr const char* kCrystal = "\xFF\xC4" "And here's a free \xFF\xD2" "memory\xFF\xB3\xFF\xA0\xFF\xD2" "crystal\xFF\xB3, kupo! If you want\xFF\xA0to mimic, come ask me!";
#endif
size_t Mark(const std::string& s, std::string_view mark, size_t from = 0) {
#if FFCC_JAPAN
    for (size_t i = from; i < s.size(); ++i) {
        const uint8_t c = uint8_t(s[i]);
        if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) ++i;
        else if (s[i] == mark[0]) return i;
    }
    return std::string::npos;
#else
    return s.find(mark, from);
#endif
}
struct Asked { uint32_t window = 0; int line = 0, choices = 0, last = -1; bool stop = false; };
std::array<Asked, 4> g_asked;
constexpr uint32_t kIndex = 0x18, kState = 0xC, kText = 0x1C;
constexpr uint32_t kAnswer = kText + 0x3CC0 - kTextShift, kChoices = kText + 0x3D14 - kChoiceShift, kChoice = kChoices + 4, kNone = kChoices + 8;
std::string OurLine(bool stop) {                // the remaster's words
#if FFCC_JAPAN
    return stop ? "\x82\xE0\x82\xCC\x82\xDC\x82\xCB\x82\xF0\x82\xE2\x82\xDF\x82\xE9" : "\x82\xE0\x82\xCC\x82\xDC\x82\xCB\x82\xF0\x82\xB7\x82\xE9";
#endif
    switch (Mem::Read8(kGameAt + 8 + 6)) {
        case 2: return stop ? "Imitieren beenden" : "Imitieren";
        case 3: return stop ? "Annulla mimik" : "Mimik";
        case 4: return stop ? "Annuler le mime" : "Mimic";
        case 5: return stop ? "Cancelar imitaci\xF3n" : "Imitar";
        default: return stop ? "I'll stop mimicking now." : "I want to mimic.";
    }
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
    g_page.own = OwnModel(work);
    const int people = (g_page.own / 100 - 1) / 2, fifth = g_page.own / 100 * 100 + 4;
    g_page.list.push_back({0, "Your own look", people});
    if (LookThere(fifth)) g_page.list.push_back({fifth, "New look", people});
    for (const Mimic& m : kMimics) if (LookThere(m.number)) g_page.list.push_back({m.number, m.name, (m.number / 100 - 1) / 2});
    for (size_t i = 0; i < g_page.list.size(); ++i) if (g_page.list[i].number == g_page.before) g_page.cursor = int(i);
    Sort();
    FfccMenus::Close(player);
}

void LooksFaces() {
    using namespace LooksCode;
    constexpr uint32_t kPrizes = 0x8032EEA8u, kFirst = 0x1C, kSize = 0x2C, kHandle = 4, kPeople = 0x28;
    const uint32_t page = Mem::Read32(kPrizes);
    if (!Valid(page)) return;
    for (uint32_t i = 0; i < std::min(Mem::Read32(page), 4u); ++i) {
        const uint32_t row = page + kFirst + i * kSize;
        if (const int look = LookOn(Mem::Read32(row + kHandle))) Mem::Write32(row + kPeople, uint32_t(look / 100 - 1) / 2);
    }
}

uint32_t LooksAsk(uint32_t window, uint32_t text, int number) {
    using namespace LooksCode;
    const uint32_t index = Mem::Read32(window + kIndex);
    if (index >= 4) return text;
    g_asked[index] = {};
    const auto q = std::find_if(std::begin(kQuestions), std::end(kQuestions), [&](const Question& k) { return k.text == number; });
    const bool match = number == kMatched || number == kOnlyOne;
    if ((q == std::end(kQuestions) && !match) || !SceneName().starts_with("mog_") || !LooksThere()) return text;
    const uint32_t work = PlayersWork(index);
    if (!work) return text;
    std::string s;
    while (s.size() < 400) if (const char c = char(Mem::Read8(text + uint32_t(s.size()))); c) s += c; else break;
    const uint32_t ours = Scratch() + 0x6000 + index * 0x200;
    if (match) {                                    // the stamps have earned them somebody
        const size_t end = Mark(s, kEnd);
        if (s.size() >= 340 || end == std::string::npos) return text;
        PutString(ours, s.insert(end, kCrystal), 0x200);
        return ours;
    }
    const size_t list = Mark(s, kList), count = list + std::strlen(kList) + 3;
    if (s.size() >= 400 || list == std::string::npos || count >= s.size() || (s[count] & 15) != q->choices - 1) return text;
    size_t at = count + 1;
    for (int i = 0; i < q->line; ++i) { at = Mark(s, kLine, at); if (at == std::string::npos) return text; at += std::strlen(kLine); }
    const bool stop = WornBy(work) != 0;
    s.insert(at, OurLine(stop) + kLine);
    s[count] = char(s[count] + 1);
    PutString(ours, s, 0x200);
    g_asked[index] = {window, q->line, q->choices + 1, -1, stop};
    return ours;
}

void LooksAsked(CpuContext* ctx, uint32_t window) {
    using namespace LooksCode;
    const auto a = std::find_if(g_asked.begin(), g_asked.end(), [&](const Asked& q) { return q.window == window; });
    if (window == 0 || a == g_asked.end()) return;
    const uint32_t player = uint32_t(a - g_asked.begin());
    if (int(Mem::Read32(window + kChoices)) == a->choices) {
        a->last = int32_t(Mem::Read32(window + kChoice));
        const bool none = a->last == a->line || a->last == int32_t(Mem::Read32(window + kNone));
        Mem::Write32(window + kAnswer, uint32_t(none ? -1 : a->last > a->line ? a->last - 1 : a->last));
    }
    if (Mem::Read32(window + kState) < 2) return;               // it closes: they have decided
    const Asked was = std::exchange(*a, {});
    const uint32_t work = PlayersWork(player);
    if (was.last != was.line || !work) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    if (was.stop) { Wear(player, work, 0); Keep(); } else LooksOpen(ctx, player);
    *ctx = *registers;
}

void LooksPads(CpuContext* ctx, bool map, bool options) {
    using namespace LooksCode;
    if (!LooksThere()) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    if (g_moves > 0 && !FfccMenus::Paused()) --g_moves;
    static int clock = 0;
    if (++clock % 32 == 0) Reached();
    for (uint32_t i = 0; i < 4; ++i) {
        const uint16_t held = Held(i), down = uint16_t(held & ~std::exchange(g_held[i], held));
        if (g_letGo[i]) { if (held) PadOff(i); else g_letGo[i] = false; continue; }
        if (g_page.open && g_page.player == i) {
            g_page.heldFor = held && !down ? g_page.heldFor + 1 : 0;
            Input(uint16_t(down | (g_page.heldFor > 8 && g_page.heldFor % 3 == 0 ? held & (kUp | kDown) : 0)));
            PadOff(i);
        } else if (!g_page.open && (down & kZ) && i == 0 && map && !options) {
            LooksOpen(ctx, i);
            PadOff(i);
        }
        if (!g_due[i] || FfccMenus::Paused()) continue;
        g_due[i] = false;
        if (const uint32_t o = Mem::Read32(kParty + i * 4); !map && Valid(o)) Redress(ctx, o);
    }
    *ctx = *registers;
}

void LooksDraw(CpuContext* ctx, bool map, bool options) {
    using namespace LooksCode;
    if (g_page.sound && !FfccSmooth::Drawing()) PlaySound(ctx, std::exchange(g_page.sound, 0));
    const bool invite = map && !options && LooksThere();
    if (!g_page.open && !invite) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);                 // the game leaves its font in another mode; measure in ours
    if (!g_page.open) {
        const std::string words = FfccControls::Hint("Z: Mimic", 0);
        const float w = p.Width(words, 0.6f) + 20;
        p.Shade(320 - w / 2, 426, w, 20, 0.6f);
        p.Line(320, 436, words, kCream, 0.6f, 0.5f);
        return;
    }
    // As in the remaster: six cards on a parchment. The menus' own artwork is not loaded in a level.
    const uint32_t art = Sheet(ctx, 0), faces = Sheet(ctx, 1);
    constexpr float left = 26, top = 62, wide = 420, high = 340, middle = left + wide / 2;
    const auto fit = [&](float x, float y, const std::string& s, int tint, float size, float room, float alpha = 1) {
        p.Line(x, y, s, tint, std::min(size, size * room / std::max(1.0f, p.Width(s, size))), 0.5f, alpha);
    };
    if (art) {
        p.Picture(faces, 462, 48, 164, 352, 0, 630, 240, 382, 1, 0xFFFFFF, 8);
        p.Picture(art, left, top, wide, high, 0, 0, 856, 411);
        p.Picture(art, 52, 24, 96, 48, 750, 420, 252, 126);
        p.Picture(art, 324, 24, 96, 48, 750, 420, 252, 126, 1, 0xFFFFFF, 8);
        p.Picture(art, middle - 125, 30, 250, 38, 0, 420, 719, 82);
        for (int i = 0; i < 2; ++i) p.Picture(art, middle - 68 + float(i) * 70, 74, 66, 30, g_page.tribes == (i == 1) ? 370.0f : 560.0f, 510, 186, 90);
        p.Picture(art, middle - 80, 378, 160, 42, 0, 510, 362, 98);
        for (int i = 0; i < 2; ++i) {
            p.Picture(art, i ? left + wide - 20 : left - 20, 212, 38, 36, 760, 820, 91, 83);
            p.Picture(art, i ? left + wide - 22 : left - 22, 212, 44, 36, 640, 820, 108, 90, 1, 0xFFFFFF, i ? 0 : 8);
        }
    } else { p.Shade(left, top, wide, high, 0.85f); p.Shade(middle - 125, 30, 250, 38, 0.85f); }
    p.Line(middle, 49, "Mimic", kGold, 0.95f, 0.5f);
    for (int i = 0; i < 2; ++i) fit(middle - 35 + float(i) * 70, 89, i ? "By Tribe" : "By Name", g_page.tribes == (i == 1) ? kGold : kGrey, 0.55f, 56);
    const int n = int(g_page.list.size()), first = g_page.cursor / kCards * kCards;
    for (int i = first; i < std::min(n, first + kCards); ++i) {
        const Entry& e = g_page.list[size_t(i)];
        const float x = left + 34 + float(i % kAcross) * 119, y = 108 + float((i - first) / kAcross) * 113;
        const bool here = i == g_page.cursor, open = Open(e.number), known = Known(e.number);
        if (art) p.Picture(art, x, y, 114, 108, here ? 0.0f : 200.0f, 612, 198, 194); else p.Shade(x, y, 114, 108, here ? 0.8f : 0.4f);
        if (const int face = FaceOf(e.number, g_page.own); known) p.Picture(faces, x + 22, y + 9, 70, 70, float(face % 11 * 88), float(face / 11 * 88), 88, 88, open ? 1.0f : 0.5f, open ? 0xFFFFFF : 0x504838);
        else p.Picture(art, x + 24, y + 10, 66, 66, float(e.people * 160), 820, 150, 150, 0.55f);
        fit(x + 57, y + 90, known ? e.name : "??????", open ? (here ? kGold : kCream) : kGrey, 0.65f, 100);
        if (here) p.Picture(art, x - 22, y + 8, 38, 38, 860, 820, 96, 96);
    }
    const int number = g_page.list[size_t(g_page.cursor)].number;
    const bool open = Open(number);
    p.Line(left + wide - 40, 89, std::to_string(first / kCards + 1) + "/" + std::to_string((n + kCards - 1) / kCards), kGrey, 0.55f, 1);
    fit(middle, 398, open ? "Confirm" : "Locked", open ? kGold : kGrey, 0.8f, 130);
    std::string words = FfccControls::Hint(open ? "A: Confirm   B: Back   Y: Order   L, R: Page" : "B: Back   Y: Order   L, R: Page", int(g_page.player));
    if (!open) { const auto how = HowTo(number); words = how[0] + (how[1].empty() ? "" : ", ") + how[1]; }
    p.Shade(0, 424, 640, 24, 0.7f);
    fit(320, 436, words, open ? kCream : kGold, 0.65f, 600);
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
