#include "../ffcc_rate.h"
#include "online_talk.h"

#include "../ffcc_controls.h"
#include "online_draw.h"
#include "online_json.h"
#include "online_looks.h"
#include "online_map.h"
#include "online_people.h"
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

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8009D69C(CpuContext* ctx);   // CMesMenu::onCalc
extern "C" void func_8009B5FC(CpuContext* ctx);   // CMesMenu::Open(text, x, y, flags, buttons, face, name)
extern "C" void func_8009AF54(CpuContext* ctx);   // CMes::Next: the next page
extern "C" void func_80095EE4(CpuContext* ctx);   // CMenuPcs::GetButtonDown
extern "C" void func_80095E70(CpuContext* ctx);   // CMenuPcs::GetButtonRepeat

namespace FfccOnline {
namespace TalkCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt, include/ffcc/mesmenu.h and mes.h.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kChalice = kGameAt + 0xC7D0, kStoryFlags = kGameAt + 8 + 0x10CC;
constexpr uint32_t kFlat = 0x80299F60u, kShown = kFlat + 0x12A0, kSceneTexts = kFlat + 0xCF20 + 0xD4, kSystemTexts = kGameAt + 0xE1E0;
constexpr uint32_t kActive = 8, kState = 0xC, kTimer = 0x10, kIndex = 0x18, kText = 0x1C, kFlags = 0x3D8C - kWindowShift, kButtons = 0x3D90 - kWindowShift;
constexpr uint32_t kChoices = kText + 0x3D14 - kChoiceShift, kChoice = kText + 0x3D18 - kChoiceShift;
constexpr int kWindowCount = 16, kSystem = 0x10000;
constexpr int kPatience = 500, kReadying = 3000, kAlone = 250;   // frames: for a friend after a scene, or getting ready for a level; for a friend's window to open

// What a friend did with a window of theirs in a scene that everybody sees. A talk with somebody is each player's own.
struct Record {
    std::string from;
    int index = 0, serial = 0, text = -1;
    std::vector<int> steps;                          // the choice at the end of every page left behind
    int choice = -1;                                 // where the pointer is now; -1: where the text puts it
    bool closed = false, used = false;
};
std::deque<Record> g_records;

enum class Role { Own, Talk, Lead, Follow };
struct Window {
    uint32_t at = 0;
    Role role = Role::Own;
    int text = -1, pages = 0, openedAt = 0, serial = 0, choice = 0, pressedAt = 0;
    std::string leader;
    int record = -1;                                 // the leader's serial, once known
};
Window g_windows[kWindowCount];

struct Friend { std::string name; int seen = 0, met = 0, told = -1; bool story = true; };
std::map<std::string, Friend> g_friends;

int g_now = 0, g_serial = 0, g_toldAt = -1000, g_holdUntil = 0, g_arrived = 0, g_diffAt = 0, g_nearSince = 0;
bool g_prepared = false;                             // this level began with everybody getting ready
bool g_company = false, g_story = true, g_first = true, g_joining = false, g_unlessNear = false;
std::string g_me, g_host, g_area;
Json g_events = Json::List();
bool g_any = false;
std::vector<std::array<int64_t, 4>> g_said;          // all that was led in this scene, for friends who arrive later
Window* g_current = nullptr;                         // the window being worked out
int g_press = -1;                                    // the buttons it gets to see; -1: the real ones
bool g_localPress = false;
constexpr uint32_t kStorySize = 0x300;               // the flags, and the numbers behind them
std::array<uint8_t, kStorySize> g_storyBefore{};
constexpr uint32_t kDiaryStart = 512;                 // the first row of every diary, no page
constexpr int kDiary = 99, kDiaryRows = 256;         // the scripts' own diary, and how many pages it has
int g_pagesBefore = 0;
int Pages() { return std::clamp(int(int32_t(Mem::Read32(ScriptGlobal(kDiary + kDiaryRows)))), 0, kDiaryRows); }

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}
uint32_t Player(uint32_t i) { const uint32_t o = Mem::Read32(kParty + i * 4); return Valid(o) && Valid(Mem::Read32(o + 0x58)) ? o : 0; }
void Note(const std::string& what) { static const bool on = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr; if (on) RT_LOG(RT_TAG_OS) << "talk: " << what << std::endl; }

// The scripts take the party's displays away for every scene and bring them back when play goes on.
bool InStory() { return (Mem::Read32(kShown) & 1) == 0; }
// At a level's opening every player says when they are ready; the scripts mark whoever has not.
bool Preparing() {
    const bool one = Mem::Read8(kGameAt + 8) != 0;
    for (uint32_t i = 0; i < (one ? 1u : 4u); ++i) if (const uint32_t p = Player(i)) if (Mem::Read16(p + 0x6F4) & 4) return true;
    return false;
}
bool Here(const std::string& id) { const auto it = g_friends.find(id); return it != g_friends.end() && it->second.seen == g_now; }

// Texts go by their number: every game reads them in its own language. On the roads the Japanese version lacks number 2, the one for
// two things at once.
#if FFCC_JAPAN
bool OnRoad() { return SceneName().compare(0, 4, "kai_") == 0; }
int Common(int number) { return number >= 2 && number < kSystem && OnRoad() ? number + 1 : number; }
#else
int Common(int number) { return number; }
#endif
int TextNumber(uint32_t text) {
    for (const uint32_t table : {kSceneTexts, kSystemTexts}) {
        const uint32_t count = std::min(Mem::Read32(table - 8), 1122u);
        for (uint32_t i = 0; i < count; ++i) if (Mem::Read32(table + i * 4) == text) return Common(int(i) + (table == kSystemTexts ? kSystem : 0));
    }
    return -1;
}

Json Row(const std::array<int64_t, 4>& values) { Json row = Json::List(); for (const int64_t v : values) row.Add(v); return row; }
void Event(const std::array<int64_t, 4>& values) { g_events.Add(Row(values)); g_any = true; if (g_said.size() < 400) g_said.push_back(values); }
Record* Find(const std::string& from, int serial) {
    for (Record& r : g_records) if (r.serial == serial && r.from == from) return &r;
    return nullptr;
}
bool Open(const Window& w) { return Valid(w.at) && Mem::Read32(w.at + kActive) && Mem::Read32(w.at + kState) <= 1; }
int Waits(CpuContext* ctx, uint32_t window) { return int(Call(ctx, 0x80099440, {window + kText})); }        // 0 still writing, 3 a choice

void Closed(Window& w) {
    if (w.role == Role::Lead) Event({2, w.at ? int64_t(Mem::Read32(w.at + kIndex)) : 0, w.serial, int64_t(int32_t(Mem::Read32(w.at + kChoice)))});
    if (w.role == Role::Talk) g_diffAt = g_now + 150;       // a stamp comes a while after the words
    w.role = Role::Own;
}

void Opened(uint32_t window, uint32_t text, int buttons, bool speaker) {
    const int index = int(Mem::Read32(window + kIndex));
    if (index < 0 || index >= kWindowCount) return;
    Window& w = g_windows[index];
    const int serial = w.serial;
    w = Window();
    w.at = window; w.openedAt = g_now; w.serial = serial;
    if ((!g_company && !InStory()) || !buttons || (w.text = TextNumber(text)) < 0) return;
    if (InStory()) {
        const auto host = g_friends.find(g_host);
        const bool follows = g_company && !MapGoing() && g_host != g_me && Here(g_host) && (host->second.told < 0 || host->second.story);
        w.role = follows ? Role::Follow : Role::Lead;
        w.leader = g_host;
    } else if (index < 4 && speaker) {
        w.role = Role::Talk;
        if (g_diffAt == 0) for (uint32_t i = 0; i < kStorySize; ++i) g_storyBefore[i] = Mem::Read8(kStoryFlags + i);
        if (g_diffAt == 0) g_pagesBefore = Pages();
    }
    Note("window " + std::to_string(index) + " text " + std::to_string(w.text) + (w.role == Role::Lead ? " leads" : w.role == Role::Talk ? " talk" : w.role == Role::Follow ? " follows" : " own"));
    if (w.role != Role::Lead) return;
    w.serial = ++g_serial;
    w.choice = int32_t(Mem::Read32(window + kChoice));
    Event({0, index, w.serial, w.text});
}

// Out of a scene: wait until every friend is out of it as well.
void Wait() {
    const bool preparing = Preparing(), story = InStory() || preparing;
    if (preparing) g_prepared = true;
    if (preparing) {                                 // only a small "Ready" in the corner says that something is to be done
        std::string ready;
        for (const auto& [id, f] : g_friends) if (Here(id) && f.told >= 0 && !f.story) ready += (ready.empty() ? "" : ", ") + f.name;
        if (!ready.empty()) ShowNotice(ready + (ready.find(',') == std::string::npos ? " is" : " are") + " ready. " + FfccControls::Hint("A: You are, too"), 1);
    }
    if (g_story && !story && g_company | g_first) { g_holdUntil = g_now + (g_prepared ? kReadying : kPatience); Note("out of the scene"); }
    if (g_story && !story) g_arrived = g_first ? g_now : 0;
    if (!g_story && story) Note("a scene begins");
    if (story) g_holdUntil = 0; else g_first = false;
    g_story = story;
    if (!g_holdUntil) return;
    std::string names;
    const View v = Look();                           // nobody waits for those who have stopped playing, nor without a server
    for (const auto& [id, f] : g_friends) {
        if (f.seen != g_now && (!v.connected || std::none_of(v.members.begin(), v.members.end(), [&](const Member& m) { return m.out && m.name.substr(0, 7) == f.name; }))) continue;
        const bool late = f.seen != g_now ? g_arrived > 0 : f.told >= 0 ? f.story : g_now - f.met < 75;
        if (late) names += (names.empty() ? "" : ", ") + f.name;
    }
    if (names.empty() || g_now > g_holdUntil) { g_holdUntil = 0; g_arrived = 0; g_prepared = false; Note(names.empty() ? "everybody is here" : "went on without " + names); return; }
    ShowNotice("Waiting for " + names + "...", 1);
}

void ShareStory() {                                  // what a talk has changed in the caravan's story
    if (g_diffAt == 0 || g_now % 25 != 0) return;
    if (g_now >= g_diffAt) g_diffAt = 0;
    Json rows = Json::List();
    bool any = false;
    for (uint32_t i = 0; i < kStorySize; ++i) {
        const uint8_t now = Mem::Read8(kStoryFlags + i), was = std::exchange(g_storyBefore[i], now);
        if (now == was) continue;
        Json row = Json::List();
        row.Add(int64_t(i)); row.Add(int64_t(now & ~was)); row.Add(int64_t(was & ~now));
        rows.Add(std::move(row)); any = true;
    }
    Json pages = Json::List();                       // written by the talk itself: the friends' scripts never come there
    for (const int count = Pages(); g_pagesBefore < count; ++g_pagesBefore) if (const uint32_t row = Mem::Read32(ScriptGlobal(kDiary + g_pagesBefore)); row != kDiaryStart) { pages.Add(int64_t(row)); any = true; }
    if (any && g_company) Tell(Json().Set("a", g_area).Set("F", std::move(rows)).Set("D", std::move(pages)));
}

uint32_t g_placed[4] = {};                           // our players who were just put beside a friend

// Who has just been put beside a friend stands inside of him and would be pushed out, and that also through walls and over the edge
// of the level: the game moves the pushed after it has looked for walls. So there is no pushing until they have walked apart.
void NoPushing(const Scene& around) {
    constexpr uint32_t kHits = 0x1C0, kPush = 2;
    static uint32_t off[4] = {}, left[4] = {};       // left: the setting without pushing; a script that has changed it since is right
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        if (off[i] != p) off[i] = 0;
        if (g_placed[i] != p) g_placed[i] = 0;
        if (!p || !g_placed[i]) continue;
        float gap = 1000;
        const auto measure = [&](float x, float y, float z) { if (std::fabs(y - GetF(p + 0x160)) < 20) gap = std::min(gap, std::hypot(x - GetF(p + 0x15C), z - GetF(p + 0x164))); };
        for (const Traveller& t : around.others) if (t.caravan == around.caravan) for (const Actor& a : t.actors) measure(a.x, a.y, a.z);
        for (uint32_t k = 0; k < 4; ++k) if (const uint32_t o = Player(k); o && k != i && g_placed[k] == o) measure(GetF(o + 0x15C), GetF(o + 0x160), GetF(o + 0x164));
        const uint32_t hits = Mem::Read32(p + kHits);
        if (gap < 14) {
            if (hits & kPush) { off[i] = p; Mem::Write32(p + kHits, left[i] = hits & ~kPush); }
            continue;
        }
        if (off[i] && hits == left[i]) Mem::Write32(p + kHits, hits | kPush);
        off[i] = g_placed[i] = 0;
    }
}

// Somebody who has left the ground of the level and falls without end is put beside a friend.
void CatchFalling(const Scene& around) {
    static float was[4] = {};
    static int falling[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = Player(i);
        const float y = p ? GetF(p + 0x160) : 0, step = std::exchange(was[i], y) - y;
        if (!p || g_story || !(step > 3 && step < 8)) { falling[i] = 0; continue; }
        if (++falling[i] < 3 * kGameRate) continue;
        falling[i] = 0;
        for (const Traveller& t : around.others) if (t.caravan == around.caravan) for (const Actor& a : t.actors) if (a.hp > 0 && a.y > y && falling[i] == 0) {
            for (const uint32_t at : {0x15Cu, 0x168u}) { PutF(p + at, a.x); PutF(p + at + 4, a.y + 1); PutF(p + at + 8, a.z); }
            was[i] = a.y; falling[i] = 1; g_placed[i] = p;
            Note("fell out of the level, now beside " + a.name);
        }
    }
}

// Two who come while the host still loads only find each other, where they came in: far from the start, in the miasma. For a
// minute and a half we look out for him: the caravan's host, as the crown of the level may be with one of us two by then.
int g_besideAt = 0;                                  // when we were put beside a friend
bool g_toHost = false;                               // and now beside the host, nobody else
std::vector<std::string> g_wereHere;                 // who was here then: a host among them has his own reasons to be elsewhere
bool Heads(const std::string& id) {
    const auto members = Look().members;
    return std::any_of(members.begin(), members.end(), [&](const auto& m) { return m.head && m.id == id; });
}
void AfterHost(const Scene& around) {
    if (!g_besideAt || g_joining || g_story || !g_company) return;
    if (g_now - g_besideAt > 90 * kGameRate || g_now < g_besideAt) { g_besideAt = 0; return; }
    for (const Traveller& t : around.others) if (t.caravan == around.caravan && std::find(g_wereHere.begin(), g_wereHere.end(), t.id) == g_wereHere.end() && Heads(t.id)) for (const Actor& a : t.actors) {
        if (a.hp <= 0) continue;
        g_besideAt = 0;
        const uint32_t me = Player(0);
        if (!me || std::hypot(a.x - GetF(me + 0x15C), a.z - GetF(me + 0x164)) < 200) return;
        g_joining = g_toHost = true; g_unlessNear = false; g_nearSince = 0;      // the chalice is with him
        return;
    }
}

// Somebody who joins his caravan on the way stands beside the friend who is nearest to the chalice.
void StandBeside(const Scene& around) {
    AfterHost(around);
    if (!g_joining || g_story || !g_company) { g_nearSince = 0; return; }
    if (g_nearSince == 0) g_nearSince = g_now;
    const bool early = !g_toHost && g_now - g_nearSince < 25;     // the chalice goes to where they carry it first; until then beside anybody, as not every place has ground where we come in
    if (early && g_unlessNear) return;
    const uint32_t chalice = Mem::Read32(kChalice);
    const Actor* best = nullptr;
    float gap = 0;
    for (const Traveller& t : around.others) if (t.caravan == around.caravan && (!g_toHost || Heads(t.id))) for (const Actor& a : t.actors) {
        const float d = Valid(chalice) ? std::hypot(a.x - GetF(chalice + 0x15C), a.z - GetF(chalice + 0x164)) : 0;
        if (a.hp > 0 && (!best || d < gap)) { best = &a; gap = d; }
    }
    if (!best) return;
    if (!early) g_joining = false;
    if (const uint32_t p = Player(0); g_unlessNear && p && std::hypot(best->x - GetF(p + 0x15C), best->z - GetF(p + 0x164)) < 60) return;
    const bool one = Mem::Read8(kGameAt + 8) != 0;   // then the second place is the moogle's
    for (uint32_t i = 0; i < (one ? 1u : 4u); ++i) if (const uint32_t p = g_placed[i] = Player(i)) for (const uint32_t at : {0x15Cu, 0x168u}) {
        PutF(p + at, best->x); PutF(p + at + 4, best->y + 1); PutF(p + at + 8, best->z);
    }
    if (early) return;
    g_besideAt = std::exchange(g_toHost, false) ? 0 : g_now;
    g_wereHere.clear();
    for (const Traveller& t : around.others) if (t.caravan == around.caravan && !t.actors.empty()) g_wereHere.push_back(t.id);
    ShowNotice("You have caught up with " + best->name + ".", 4);
    RT_LOG(RT_TAG_OS) << "online: joined the friends at " << best->x << " " << best->z << std::endl;
}

} // namespace TalkCode

void TalkHear(const Told& told) {
    using namespace TalkCode;
    const Json& m = *told.what;
    if (const std::vector<Json>& v = m["v"].Items(); !v.empty()) { Friend& f = g_friends[told.from]; f.told = g_now; f.story = v[0].Int() != 0; }
    for (const Json& row : m["F"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 3 || v[0].Int() < 0 || v[0].Int() >= int64_t(kStorySize)) continue;
        const uint32_t at = kStoryFlags + uint32_t(v[0].Int());
        const auto changed = [&](uint8_t b) { return uint8_t((b | v[1].Int()) & ~v[2].Int()); };
        Mem::Write8(at, changed(Mem::Read8(at)));
        uint8_t& before = g_storyBefore[size_t(v[0].Int())];
        before = changed(before);                    // not to be told again as ours
        Note("story byte " + std::to_string(v[0].Int()) + " from " + told.from);
    }
    for (const Json& page : m["D"].Items()) {
        const uint32_t row = uint32_t(page.Int());
        int count = Pages();
        bool known = false;
        for (int i = 0; i < count; ++i) known |= Mem::Read32(ScriptGlobal(kDiary + i)) == row;
        if (known || row == kDiaryStart || count + 2 > kDiaryRows) continue;
        const bool even = g_pagesBefore == count;
        if (count == 0) Mem::Write32(ScriptGlobal(kDiary + count++), kDiaryStart);
        Mem::Write32(ScriptGlobal(kDiary + count++), row);
        Mem::Write32(ScriptGlobal(kDiary + kDiaryRows), uint32_t(count));
        if (even) g_pagesBefore = count;
        Note("diary page " + std::to_string((row & 511) + 2) + " from " + told.from);
    }
    std::vector<int> known;                          // of what was said before we came, only what we have not heard
    for (const Record& r : g_records) if (r.from == told.from) known.push_back(r.serial);
    for (const char* const key : {"Ta", "Tt"}) for (const Json& row : m[key].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 4) continue;
        const int type = int(v[0].Int()), serial = int(v[2].Int()), choice = int(std::clamp<int64_t>(v[3].Int(), -1, 63));
        if (key[1] == 'a' && std::find(known.begin(), known.end(), serial) != known.end()) continue;
        if (type == 0) {
            if (Find(told.from, serial)) continue;
            Record r;
            r.from = told.from; r.index = int(v[1].Int()); r.serial = serial; r.text = int(v[3].Int());
            g_records.push_back(std::move(r));
            if (g_records.size() > 60) g_records.pop_front();
            continue;
        }
        Record* r = Find(told.from, serial);
        if (!r) continue;
        r->choice = choice;
        if (type == 1 && r->steps.size() < 200) { r->steps.push_back(choice); r->choice = -1; }
        if (type == 2) r->closed = true;
    }
}

void TalkFrame(CpuContext* ctx, const Scene& around, const std::string& area) {
    using namespace TalkCode;
    ++g_now;
    g_me = around.me; g_host = around.host;
    if (area != g_area) {
        g_area = area; g_besideAt = 0; g_story = g_first = true; g_prepared = false; g_toldAt = -1000;
        for (auto it = g_friends.begin(); it != g_friends.end();) {     // whoever set off with us is expected here, too
            if (g_now - it->second.seen > 250 || it->second.name.empty()) { it = g_friends.erase(it); continue; }
            it->second.told = -1; it->second.story = true;
            ++it;
        }
    }
    g_company = false;
    bool late = false;
    if (around.area == area) for (const Traveller& t : around.others) if (t.caravan == around.caravan && !t.actors.empty()) {
        Friend& f = g_friends[t.id];
        if (f.seen != g_now - 1) f.met = g_now;
        f.seen = g_now; f.name = t.actors.front().name;
        if (f.met == g_now) std::erase_if(g_friends, [&](const auto& old) { return old.first != t.id && old.second.name == f.name && g_now - old.second.seen > 1; });     // back after a lost connection: nobody waits for who they were
        late |= g_now - f.met == 3;
        g_company = true;
    }
    const bool before = g_story;
    Wait();
    for (Window& w : g_windows) {
        if (w.role != Role::Lead && w.role != Role::Talk) continue;
        if (!Open(w)) { Closed(w); continue; }
        if (const int choice = int32_t(Mem::Read32(w.at + kChoice)); w.role == Role::Lead && choice != w.choice && Waits(ctx, w.at) == 3) {
            w.choice = choice;
            Event({3, int64_t(Mem::Read32(w.at + kIndex)), w.serial, choice});
        }
    }
    ShareStory();
    StandBeside(around);
    CatchFalling(around);
    NoPushing(around);
    if (!g_company) { g_events = Json::List(); g_any = false; return; }
    if (g_any || before != g_story || g_now - g_toldAt > 50) {
        Json state = Json::List();
        state.Add(int64_t(g_story));
        Json m = Json().Set("a", area).Set("v", std::move(state));
        if (g_any) m.Set("Tt", std::move(g_events));
        Tell(m);
        g_events = Json::List(); g_any = false; g_toldAt = g_now;
    }
    // After the news: whoever was here before has heard all of it, the others need it from the beginning.
    if (late && !g_said.empty()) {
        Json said = Json::List();
        for (const auto& row : g_said) said.Add(Row(row));
        Tell(Json().Set("a", area).Set("Ta", std::move(said)));
        Note("said again for a friend who came later, " + std::to_string(g_said.size()));
    }
}

void TalkGone() {
    using namespace TalkCode;
    for (Window& w : g_windows) w = Window();
    g_records.clear(); g_said.clear();
    g_events = Json::List();
    g_any = g_company = false;
    g_holdUntil = g_diffAt = 0;
    g_area.clear();
}

void TalkApart() { TalkCode::g_friends.clear(); }
bool TalkHolding() { return TalkCode::g_holdUntil != 0; }
void TalkJoin(bool join, bool unlessNear) { TalkCode::g_joining = join; TalkCode::g_toHost = false; if (join) TalkCode::g_besideAt = 0; TalkCode::g_unlessNear = unlessNear; TalkCode::g_nearSince = 0; }
bool TalkJoining() { return TalkCode::g_joining; }

void TalkWindow(CpuContext* ctx) {
    using namespace TalkCode;
    const uint32_t window = ctx->gpr[3];
    const int index = int(Mem::Read32(window + kIndex));
    Window* w = index >= 0 && index < kWindowCount ? &g_windows[index] : nullptr;
    if (!w || w->role == Role::Own || w->role == Role::Talk || !Open(*w)) { func_8009D69C(ctx); return; }
    g_current = w;
    if (w->role == Role::Lead) { func_8009D69C(ctx); g_current = nullptr; return; }

    if (w->record < 0) {
        for (Record& r : g_records) if (!r.used && r.from == w->leader && r.index == index && r.text == w->text) { r.used = true; w->record = r.serial; break; }
    }
    const Record* r = w->record >= 0 ? Find(w->leader, w->record) : nullptr;
    if (!Here(w->leader) || (!r && g_now - w->openedAt > kAlone)) {
        Note("window " + std::to_string(index) + ": nobody leads, our player goes on");
        w->role = Role::Own;
        g_current = nullptr;
        func_8009D69C(ctx);
        return;
    }
    bool press = false;
    if (r && Mem::Read32(window + kState) == 1 && int32_t(Mem::Read32(window + kTimer)) > 0) {
        const auto registers = std::make_unique<CpuContext>(*ctx);
        ctx->gpr[1] -= 0x100;
        const bool behind = w->pages < int(r->steps.size());
        const int choice = behind ? r->steps[size_t(w->pages)] : r->choice;
        if (Waits(ctx, window) == 3 && choice >= 0 && choice < int32_t(Mem::Read32(window + kChoices))) Mem::Write32(window + kChoice, uint32_t(choice));
        press = (behind || r->closed) && g_now - w->pressedAt >= 3;
        if (press) w->pressedAt = g_now;
        *ctx = *registers;
    }
    const uint32_t buttons = Mem::Read32(window + kButtons);
    Mem::Write32(window + kButtons, 1);
    g_press = press ? 0x100 : 0;
    g_localPress = false;
    func_8009D69C(ctx);
    g_press = -1;
    g_current = nullptr;
    Mem::Write32(window + kButtons, buttons);
    if (g_localPress) if (const auto it = g_friends.find(w->leader); it != g_friends.end()) ShowNotice(it->second.name + " leads this conversation.", 2);
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_windowopen_8009b5fc(CpuContext* ctx) {
    using namespace TalkCode;
    const uint32_t window = ctx->gpr[3], text = ctx->gpr[4];
    // The prize page takes the level's windows away while the moogle may still have something to say (the page stays open as long as
    // friends choose). Opening a window that is not there wrote over the console's list of threads, and the game stood still.
    if (window < 0x80000000u) {
        RT_LOG(RT_TAG_OS) << "online: no window for a text, left out" << std::endl;
        return;
    }
    const int buttons = int(ctx->gpr[8]);
    const bool speaker = int32_t(ctx->gpr[9]) >= 0 || int32_t(ctx->gpr[10]) >= 0;
    if (const uint32_t index = Mem::Read32(window + kIndex); index < uint32_t(kWindowCount)) Closed(g_windows[index]);
    ctx->gpr[7] &= ~0x2000u;                               // a picture of a handheld beside the text
    ctx->gpr[4] = LooksAsk(window, text, TextNumber(text));
    func_8009B5FC(ctx);
    Opened(window, text, buttons, speaker);
}
REGISTER_NATIVE_FUNCTION_AS(0x8009B5FC, online_windowopen_8009b5fc, "online_windowopen_8009b5fc");

extern "C" void online_nextpage_8009af54(CpuContext* ctx) {
    using namespace TalkCode;
    if (g_current && ctx->gpr[3] == g_current->at + kText) {
        if (g_current->role == Role::Lead) Event({1, int64_t(Mem::Read32(g_current->at + kIndex)), g_current->serial, int64_t(int32_t(Mem::Read32(g_current->at + kChoice)))});
        ++g_current->pages;
    }
    func_8009AF54(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8009AF54, online_nextpage_8009af54, "online_nextpage_8009af54");

extern "C" void online_buttondown_80095ee4(CpuContext* ctx) {
    using namespace TalkCode;
    func_80095EE4(ctx);
    if (g_press < 0) return;
    if (ctx->gpr[3] & 0x100) g_localPress = true;
    ctx->gpr[3] = uint32_t(g_press);
}
REGISTER_NATIVE_FUNCTION_AS(0x80095EE4, online_buttondown_80095ee4, "online_buttondown_80095ee4");

extern "C" void online_buttonrepeat_80095e70(CpuContext* ctx) {
    func_80095E70(ctx);
    if (TalkCode::g_press >= 0) ctx->gpr[3] = 0;
}
REGISTER_NATIVE_FUNCTION_AS(0x80095E70, online_buttonrepeat_80095e70, "online_buttonrepeat_80095e70");

#endif // RECOMP_PROJECT_FFCC
