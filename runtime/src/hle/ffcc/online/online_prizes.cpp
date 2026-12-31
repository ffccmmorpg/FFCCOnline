#include "../ffcc_rate.h"
#include "online_prizes.h"

#include "online_draw.h"
#include "online_json.h"
#include "online_looks.h"
#include "online_make.h"
#include "online_menu.h"
#include "online_people.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <tuple>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8001440C(CpuContext* ctx);   // CGame::GetBossArtifact(players, score)
extern "C" void func_8013D59C(CpuContext* ctx);   // CMenuPcs::createBonus
extern "C" void func_8013D410(CpuContext* ctx);   // CMenuPcs::destroyBonus
extern "C" void func_8013473C(CpuContext* ctx);   // CMenuPcs::CalcSelectWait: the players choose

bool FfccOnlineTravelling();

namespace FfccOnline {
namespace PrizeCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, config/GCCP01/symbols.txt, src/bonus_menu.cpp and include/ffcc.
constexpr uint32_t kGameAt = 0x8021EEC0u, kParty = kGameAt + 0xC5B0, kWorks = kGameAt + 0xC5C0, kOnePlayer = kGameAt + 8;
constexpr uint32_t kStageTable = kGameAt + 8 + 0x28, kStage = kGameAt + 8 + 0x13CC, kBossTable = kGameAt + 0xC7E4, kItemNames = kGameAt + 0xE17C;
constexpr uint32_t kFound = 0x1F6, kName = 0x3CA, kScores = 0xBC4;                                         // CCaravanWork
constexpr uint32_t kMenuPcs = 0x802EA1C0u, kStateAt = kMenuPcs + 0x82C, kWindowAt = kMenuPcs + 0x848, kSpritesAt = kMenuPcs + 0x84C;
constexpr uint32_t kSummaryAt = 0x8032EEA8u, kPlacesAt = 0x8032EEB0u;
constexpr uint32_t kTakenMask = 8, kMissingMask = 9, kItemsAt = 0xA, kPeople = 0x1C, kPersonSize = 0x2C, kSlot = 0, kRank = 0x18, kPicked = 0x24;   // BonusSummaryData
constexpr uint32_t kReady = 0xB, kTurn = 0xE, kFinish = 0x18, kDelay = 0x1A, kPhase = 0x1C, kPointer = 0x26;               // BonusMenuState
constexpr uint32_t kPads = 0x80244140u + 4, kPadSize = 0x54, kDown = 4, kRepeat = 0x10;
constexpr int kNoWindow = 3, kChoosing = 4, kPrizes = 8;
#if FFCC_JAPAN
constexpr int kNameForms = 1, kNameForm = 0;
#else
constexpr int kNameForms = 5, kNameForm = 4;       // each item has five: with an article, for several and so on
#endif
constexpr int kPatience = 40 * kGameRate, kGoneAfter = 10 * kGameRate;           // frames: a turn without a touch; a friend out of reach
constexpr int kNoRing = 45 * kGameRate;                                   // a friend still has their mail open: the others choose first
constexpr int kNoSign = 180 * kGameRate, kNoMail = 300 * kGameRate;              // nothing moves at a friend who chooses, or reads: the others may leave

struct Card { int slot = 0, total = 0, artifact = 0, food = 0; std::string name; std::vector<int> found; };
struct Side {                                    // one PC of the caravan
    std::vector<Card> cards;
    std::map<int, int> picks;                    // player -> prize, -1: none
    int late = 0, pointer = -1, seen = 0;        // late: how often it let the others go first
    bool ring = false;
    bool passed = false;                         // did nothing for so long that the others here go first
};
struct Turn { std::string pc; int slot = 0; std::string name; };
struct Plan {
    bool known = false;
    int rule = kOneEach;
    std::array<int, kPrizes> items{};
    std::vector<Turn> order;
    bool operator==(const Plan& o) const {
        return rule == o.rule && items == o.items && std::equal(order.begin(), order.end(), o.order.begin(), o.order.end(),
            [](const Turn& a, const Turn& b) { return a.pc == b.pc && a.slot == b.slot; });
    }
};

std::map<std::string, Side> g_friends;
Side g_mine;
Plan g_plan;
std::string g_area, g_me, g_inputs;              // g_me: what we were called when the choice began
int g_now = 0, g_toldAt = -1000, g_frames = 0, g_idle = 0;
bool g_ring = false, g_together = false, g_over = false, g_drawing = false, g_news = false;
struct Place { float x, y, alpha; int number; };
std::vector<Place> g_places;                     // too high for the game's picture
std::string g_from;                              // where we have had our prizes
std::string g_line;                              // whose turn it is
std::string g_sign;                              // the last sign of life of whoever we wait for
int g_signAt = 0;

uint32_t Call(CpuContext* ctx, uint32_t target, std::initializer_list<uint32_t> args) {
    int r = 3;
    for (const uint32_t a : args) ctx->gpr[r++] = a;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}
bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
int Short(uint32_t a) { return int16_t(Mem::Read16(a)); }
std::string TextAt(uint32_t at, size_t limit) {
    std::string out;
    for (uint32_t i = 0; Valid(at) && i < limit; ++i) { const char c = char(Mem::Read8(at + i)); if (!c) break; out += c; }
    return out;
}
std::string ItemName(int item) { const uint32_t names = Mem::Read32(kItemNames); return Valid(names) && item > 0 ? TextAt(Mem::Read32(names + uint32_t(item * kNameForms + kNameForm) * 4), 40) : ""; }
std::string Clean(const std::string& s) { std::string out; for (const char c : s) if (out.size() < 16 && uint8_t(c) >= 0x20) out += c; return out; }
bool Friend(const Traveller& t, const Scene& around) { return t.caravan == around.caravan; }

std::vector<Card> MyCards() {
    std::vector<Card> out;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t work = Mem::Read32(kWorks + i * 4);
        if (!Valid(work) || !Valid(Mem::Read32(kParty + i * 4)) || (i && Mem::Read8(kOnePlayer))) continue;
        const auto score = [&](uint32_t n) { return int(Mem::Read16(work + kScores + n * 2)); };
        Card c;
        c.slot = int(i); c.name = TextAt(work + kName, 16);
        c.food = std::clamp(score(3) + score(4), 0, 100);
        c.artifact = score(0) + score(1) - score(2);
        c.total = std::clamp(c.food + c.artifact, 0, 999);
        for (uint32_t k = 0; k < 4; ++k) if (const int item = Short(work + kFound + k * 2); item > 0) c.found.push_back(item);
        out.push_back(std::move(c));
    }
    return out;
}

// ---- what the PCs tell each other: always the whole state, so that nothing depends on a single message
void Say() {
    Json cards = Json::List(), picks = Json::List();
    for (const Card& c : g_mine.cards) {
        Json row = Json::List(), found = Json::List();
        for (const int v : {c.slot, c.total, c.artifact, c.food}) row.Add(v);
        for (const int item : c.found) found.Add(item);
        row.Add(PlainName(c.name)); row.Add(found);
        cards.Add(row);
    }
    for (const auto& [slot, prize] : g_mine.picks) { Json row = Json::List(); row.Add(slot); row.Add(prize); picks.Add(row); }
    Json out;
    out.Set("c", cards).Set("k", picks).Set("l", g_mine.late).Set("s", g_mine.pointer).Set("r", g_mine.ring);
    if (g_plan.known) {
        Json items = Json::List(), order = Json::List();
        for (const int item : g_plan.items) items.Add(item);
        for (const Turn& t : g_plan.order) { Json row = Json::List(); row.Add(t.pc); row.Add(t.slot); row.Add(t.name); order.Add(row); }
        out.Set("p", Json().Set("r", g_plan.rule).Set("i", items).Set("o", order));
    }
    Tell(Json().Set("a", g_area).Set("pz", out));
    g_toldAt = g_now;
    g_news = false;
}

void Settle(CpuContext* ctx, const Scene& around) {               // the host's part
    const int stage = Short(kStage);
    if (stage < 0 || stage >= 15 || !Valid(Mem::Read32(kBossTable))) return;
    struct Entry { std::string pc; const Card* card; };
    std::vector<Entry> all;
    std::map<std::string, std::vector<int>> found;                 // by name: a friend who came back has another id
    for (const auto& [pc, side] : g_friends) for (const Card& c : side.cards) found[c.name] = c.found;
    const auto add = [&](const std::string& pc, const Side& side) { for (const Card& c : side.cards) { all.push_back({pc, &c}); found[c.name] = c.found; } };
    add(around.me, g_mine);
    for (const Traveller& t : around.others) if (Friend(t, around)) if (const auto it = g_friends.find(t.id); it != g_friends.end()) add(t.id, it->second);
    std::string inputs = std::to_string(stage) + "," + std::to_string(Mem::Read32(kStageTable + uint32_t(stage) * 4));
    int total = 0;
    for (const Entry& e : all) { total += e.card->total; inputs += ";" + e.pc + "," + std::to_string(e.card->slot) + "," + std::to_string(e.card->total) + "," + std::to_string(e.card->artifact); }
    for (const auto& [name, items] : found) for (const int item : items) inputs += "." + std::to_string(item);
    const int rule = CurrentJourney().caravan.prizes;
    if (g_plan.known && rule != g_plan.rule && g_mine.picks.empty() && std::all_of(g_friends.begin(), g_friends.end(), [](const auto& f) { return f.second.picks.empty(); })) {
        g_plan.rule = rule; g_news = true;                         // changed in the level: it counts until somebody has chosen
    }
    if (all.empty() || (g_plan.known && inputs == g_inputs)) return;
    g_inputs = inputs;

    Plan plan;
    plan.known = true;
    plan.rule = g_plan.known ? g_plan.rule : rule;
    plan.items.fill(-1);
    size_t n = 0;
    for (const auto& [name, items] : found) for (const int item : items) if (n < 4) plan.items[n++] = item;
    // The game's scale is made for four at most.
    const int people = int(all.size()), counted = std::min(people, 4);
    g_drawing = true;
    const uint32_t boss = Call(ctx, 0x8001440C, {kGameAt, uint32_t(counted), uint32_t(total * counted / people)});
    g_drawing = false;
    for (uint32_t i = 0; i < 4; ++i) plan.items[4 + i] = Short(boss + i * 2);
    static std::mt19937 dice{std::random_device{}()};
    std::shuffle(all.begin(), all.end(), dice);                    // equal scores: by chance
    std::stable_sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
        return std::tuple(a.card->total, a.card->artifact, a.card->food) > std::tuple(b.card->total, b.card->artifact, b.card->food); });
    for (const Entry& e : all) plan.order.push_back({e.pc, e.card->slot, e.card->name});
    g_plan = plan;
    g_news = true;
}

// ---- the choice
uint32_t Person(uint32_t summary, int rank) {
    const int count = int(Mem::Read32(summary));
    for (int i = 0; i < count && i < 4; ++i) if (const uint32_t p = summary + kPeople + uint32_t(i) * kPersonSize; int(Mem::Read32(p + kRank)) == rank) return p;
    return 0;
}
bool InReach(const Side& s) { return g_frames - s.seen < kGoneAfter; }

// Whose turn it is; nullptr: everybody else is through.
const Turn* Next(bool& mine, const Turn** after) {
    const std::string now = Around().me;
    const bool renamed = !now.empty() && now != g_me;              // back after a lost line: the others went on without us
    std::vector<std::pair<int, const Turn*>> left;
    bool ours = false;
    for (const Turn& t : g_plan.order) {
        const bool here = t.pc == g_me;
        ours |= here;
        if (here ? renamed || g_mine.picks.count(t.slot) != 0 : false) continue;
        if (!here) {
            const auto it = g_friends.find(t.pc);
            if (it == g_friends.end() || it->second.picks.count(t.slot) || !InReach(it->second)) continue;
            const bool reads = !it->second.ring && g_frames > kNoRing;      // still busy with the mail: the others choose first, but wait with leaving
            left.emplace_back(it->second.late + (it->second.passed ? 100000 : reads ? 50000 : 0), &t);
        } else left.emplace_back(g_mine.late, &t);
    }
    std::stable_sort(left.begin(), left.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    mine = left.empty() || left[0].second->pc == g_me;
    if (after) { *after = nullptr; for (const auto& [late, t] : left) if (t->pc != g_me) { *after = t; break; } }
    return left.empty() ? nullptr : left[0].second;
}

void Choose(CpuContext* ctx) {
    const uint32_t summary = Mem::Read32(kSummaryAt), state = Mem::Read32(kStateAt), window = Mem::Read32(kWindowAt);
    g_line.clear();
    if (!g_ring || !Valid(summary) || !Valid(state) || !Valid(window)) { func_8013473C(ctx); return; }
    ++g_frames;
    const Scene around = Around();
    for (const Traveller& t : around.others) if (Friend(t, around)) if (const auto it = g_friends.find(t.id); it != g_friends.end()) it->second.seen = g_frames;

    const bool inTurn = g_plan.rule == kOneEach && g_together;
    int taken = 0;
    if (g_plan.rule == kOneEach) {
        for (const auto& [slot, prize] : g_mine.picks) if (prize >= 0) taken |= 1 << prize;
        if (g_together) for (const auto& [pc, side] : g_friends) for (const auto& [slot, prize] : side.picks) if (prize >= 0) taken |= 1 << prize;
    }
    Mem::Write8(summary + kTakenMask, uint8_t(taken));

    const int count = int(Mem::Read32(summary)), turn = Short(state + kTurn);
    const bool started = Mem::Read8(state + kReady) != 0;
    const uint32_t person = started ? Person(summary, turn) : Person(summary, 0);
    const bool quiet = started && Short(window + 10) == kNoWindow && Short(state + kDelay) == 0;       // nothing being decided
    bool mine = true;
    uint32_t answered = 0;
    const Turn* after = nullptr;
    const bool through = started && turn >= count;                  // our players have chosen: nobody goes on before the others have, too
    const Turn* const next = inTurn || (g_together && through) ? Next(mine, &after) : nullptr;
    if (!quiet && started) mine = true;                             // what has begun is finished
    if (started && turn < count && person) {
        const uint32_t slot = Mem::Read32(person + kSlot) & 3;
        if (mine && quiet && g_plan.rule == kOneEach && (taken | Mem::Read8(summary + kMissingMask)) == 0xFF) {
            g_mine.picks[int(slot)] = -1;
            Mem::Write16(state + kTurn, uint16_t(turn + 1));
            ShowNotice("There are no prizes left.", 4);
            Say();
        }
        if (inTurn) {
            const uint32_t pad = kPads + slot * kPadSize;
            const bool asked = Short(window + 10) == 1;                 // "Cancel item selection?"
            g_idle = !mine || (!quiet && !asked) || Mem::Read16(pad + kDown) || Mem::Read16(pad + kRepeat) ? 0 : g_idle + 1;
            if (asked && g_idle > kPatience) { Mem::Write16(pad + kDown, 0x200); answered = pad + kDown; }     // no: then the others' turn comes
            if (quiet && mine && after && g_idle > kPatience) {              // somebody has walked away: the others need not wait
                g_idle = 0;
                g_mine.late = g_friends[after->pc].late + 1;
                for (const auto& [pc, side] : g_friends) if (InReach(side)) g_mine.late = std::max(g_mine.late, side.late + 1);
                Say();
                mine = false;
            }
        }
    }
    if (next) {
        if (!mine) {
            Side& their = g_friends[next->pc];
            const std::string sign = next->pc + std::to_string(next->slot) + "," + std::to_string(their.pointer) + "," + std::to_string(their.late);
            if (sign != g_sign) { g_sign = sign; g_signAt = g_frames; }
            if (g_frames - g_signAt > (their.ring ? kNoSign : kNoMail)) { their.passed = true; g_sign.clear(); }
            if (through && !their.passed) Mem::Write16(state + kFinish, 0);
            g_line = their.ring ? next->name + " is choosing" : "Waiting for " + next->name;
            if (const int at = g_friends[next->pc].pointer; at >= 0 && started && Short(state + kPointer) != at) Mem::Write16(state + kPointer, uint16_t(at));
        } else if (turn < count) g_line = next->name + ", choose your prize!";
    } else if (inTurn && quiet && turn < count && person) {        // back after a lost line, and the others are through
        for (const Card& c : g_mine.cards) if (c.slot == int(Mem::Read32(person + kSlot))) g_line = c.name + ", choose your prize!";
    }

    std::array<std::array<uint16_t, 2>, 5> pads{};
    if (!mine) for (uint32_t i = 0; i < 5; ++i) for (uint32_t k = 0; k < 2; ++k) {
        const uint32_t at = kPads + i * kPadSize + (k ? kRepeat : kDown);
        pads[i][k] = Mem::Read16(at);
        Mem::Write16(at, 0);
    }
    func_8013473C(ctx);
    if (answered) Mem::Write16(answered, 0);
    if (!mine) for (uint32_t i = 0; i < 5; ++i) for (uint32_t k = 0; k < 2; ++k) Mem::Write16(kPads + i * kPadSize + (k ? kRepeat : kDown), pads[i][k]);

    if (started && person && Short(state + kTurn) > turn && !g_mine.picks.count(int(Mem::Read32(person + kSlot)))) {
        const int prize = int32_t(Mem::Read32(person + kPicked));
        g_mine.picks[int(Mem::Read32(person + kSlot))] = prize >= 0 && prize < kPrizes ? prize : -1;
        RT_LOG(RT_TAG_OS) << "online: player " << Mem::Read32(person + kSlot) << " chose prize " << prize << " item " << (prize >= 0 ? Short(summary + kItemsAt + uint32_t(prize) * 2) : 0) << std::endl;
        g_mine.pointer = -1;
        g_idle = 0;
        if (g_together) Say();
    } else if (inTurn && mine && started && turn < count && g_mine.pointer != Short(state + kPointer)) {
        g_mine.pointer = Short(state + kPointer);
        Say();
    }
}

void Begin(CpuContext* ctx) {                                      // in the middle of createBonus: the scores are known, the prizes not yet
    const Scene around = Around();
    const uint32_t summary = Mem::Read32(kSummaryAt);
    g_ring = true;
    g_me = around.me;
    g_frames = g_idle = 0;
    // The server lists nobody whose body has been put away, but it counts them; whoever has told of their scores is still with us.
    g_together = g_plan.known && (std::any_of(around.others.begin(), around.others.end(), [&](const Traveller& t) { return Friend(t, around); }) ||
        (around.friends > 1 && std::any_of(g_plan.order.begin(), g_plan.order.end(), [&](const Turn& t) { return t.pc != g_me && g_friends.count(t.pc); })));
    if (!g_together) { g_plan = Plan(); g_plan.rule = CurrentJourney().caravan.prizes; }
    for (auto& [pc, side] : g_friends) { side.seen = 0; side.passed = false; }
    g_sign.clear();
    RT_LOG(RT_TAG_OS) << "online: the choice begins, " << (g_plan.rule == kShared ? "shared prizes" : "one prize each") << (g_together ? ", together" : ", alone") << std::endl;
    if (!g_together) { func_8001440C(ctx); return; }
    const uint32_t boss = Scratch() + 0x5900;
    for (uint32_t i = 0; i < kPrizes; ++i) Mem::Write16(i < 4 ? summary + kItemsAt + i * 2 : boss + (i - 4) * 2, uint16_t(int16_t(g_plan.items[i])));
    std::string log;
    for (const int item : g_plan.items) log += " " + std::to_string(item);
    for (const Turn& t : g_plan.order) log += ", " + t.name;
    RT_LOG(RT_TAG_OS) << "online: prizes" << log << std::endl;
    ctx->gpr[3] = boss;
}

void Rank() {                                                      // our players among themselves, as in the common order
    const uint32_t summary = Mem::Read32(kSummaryAt);
    if (!Valid(summary)) return;
    uint32_t rank = 0;
    const int count = std::min(int(Mem::Read32(summary)), 4);
    std::vector<uint32_t> people;
    for (int r = 0; r < count; ++r) if (const uint32_t p = Person(summary, r)) people.push_back(p);
    for (const Turn& t : g_plan.order) if (t.pc == g_me)
        for (auto it = people.begin(); it != people.end(); ++it) if (int(Mem::Read32(*it + kSlot)) == t.slot) { Mem::Write32(*it + kRank, rank++); people.erase(it); break; }
    for (const uint32_t p : people) Mem::Write32(p + kRank, rank++);
}

} // namespace PrizeCode

void PrizesHear(const Told& told, const Scene& around) {
    using namespace PrizeCode;
    const Json& m = (*told.what)["pz"];
    if (!m.IsObject()) return;
    const auto number = [](const Json& j, int low, int high) { return int(std::clamp<int64_t>(j.Int(low), low, high)); };
    Side& side = g_friends[told.from];
    side.cards.clear();
    for (const Json& row : m["c"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 6 || side.cards.size() >= 4) continue;
        Card c;
        c.slot = number(v[0], 0, 3); c.total = number(v[1], 0, 999); c.artifact = number(v[2], -99999, 99999); c.food = number(v[3], 0, 100);
        c.name = Clean(v[4].Text());
        for (const Json& item : v[5].Items()) if (const int i = number(item, 0, 0x4FF); i > 0 && c.found.size() < 4) c.found.push_back(i);
        side.cards.push_back(std::move(c));
    }
    side.late = number(m["l"], 0, 1000); side.pointer = number(m["s"], -1, kPrizes - 1); side.ring = m["r"].True(); side.seen = g_frames;
    for (const Json& row : m["k"].Items()) {
        const std::vector<Json>& v = row.Items();
        if (v.size() < 2) continue;
        const int slot = number(v[0], 0, 3), prize = number(v[1], -1, kPrizes - 1);
        if (!side.picks.emplace(slot, prize).second || !g_ring) continue;
        const auto who = std::find_if(side.cards.begin(), side.cards.end(), [&](const Card& c) { return c.slot == slot; });
        const std::string name = who == side.cards.end() ? "A friend" : who->name, item = prize >= 0 ? ItemName(g_plan.items[size_t(prize)]) : "";
        ShowNotice(prize < 0 ? name + " takes nothing." : item.empty() ? name + " has chosen." : name + " takes " + item + ".", 4);
        RT_LOG(RT_TAG_OS) << "online: " << name << " took prize " << prize << " " << item << std::endl;
    }
    if (told.from != around.host || g_ring || g_over || !m["p"].IsObject()) return;
    Plan plan;
    plan.known = true;
    plan.rule = number(m["p"]["r"], 0, 1);
    plan.items.fill(-1);
    size_t n = 0;
    for (const Json& item : m["p"]["i"].Items()) if (n < plan.items.size()) plan.items[n++] = number(item, -1, 0x4FF);
    for (const Json& row : m["p"]["o"].Items()) if (const std::vector<Json>& v = row.Items(); v.size() >= 3 && plan.order.size() < 64) plan.order.push_back({v[0].Text(), number(v[1], 0, 3), Clean(v[2].Text())});
    g_plan = std::move(plan);
}

void PrizesFrame(CpuContext* ctx, const Scene& around, const std::string& area) {
    using namespace PrizeCode;
    ++g_now;
    g_area = area;
    const int stage = Short(kStage);
    // Ours is over, a friend still chooses: he may have missed what we took while he was gone, and would wait for us.
    if (g_over && g_together && g_now - g_toldAt > 25 && std::any_of(g_friends.begin(), g_friends.end(), [](const auto& f) { return f.second.ring; })) Say();
    if (g_over || stage < 0 || stage >= 15) return;
    if (!g_ring && g_now % 25 == 0) {
        std::vector<Card> cards = MyCards();
        const auto same = [](const Card& a, const Card& b) { return a.slot == b.slot && a.total == b.total && a.artifact == b.artifact && a.name == b.name && a.found == b.found; };
        if (!std::equal(cards.begin(), cards.end(), g_mine.cards.begin(), g_mine.cards.end(), same)) { g_mine.cards = std::move(cards); g_news = true; }
        const bool begun = std::any_of(g_friends.begin(), g_friends.end(), [](const auto& f) { return f.second.ring; });
        if (around.host == around.me && !(begun && g_plan.known)) Settle(ctx, around);
    }
    if (g_news || g_now - g_toldAt > 75) Say();
}

const std::string& PrizesFrom(const std::string& now) {
    using namespace PrizeCode;
    if (!now.empty() && now != g_from && now != "world" && now.rfind("farewell", 0) != 0 && now.rfind("ffcc_", 0) != 0) g_from.clear();
    return g_from;
}
bool PrizesKnown() { return PrizeCode::g_plan.known; }

// After a level whose tree gives no myrrh the script puts the players away before the choice begins. What was agreed until then
// counts; without bodies there are no scores of ours to tell any more.
void PrizesApart(const Scene& around, const std::string& area) {
    using namespace PrizeCode;
    ++g_now;
    g_area = area;
    for (const Told& t : TakeTold()) if ((*t.what)["a"].Text() == area) PrizesHear(t, around);
    const bool waited = std::any_of(g_friends.begin(), g_friends.end(), [](const auto& f) { return f.second.ring; });
    if (g_over ? g_together && waited && g_now - g_toldAt > 25 : g_news || g_now - g_toldAt > 75) Say();
}

void PrizesGone() {
    using namespace PrizeCode;
    if (g_ring) return;                                            // until the choice is over
    g_friends.clear(); g_mine = Side(); g_plan = Plan(); g_inputs.clear(); g_line.clear();
    g_over = g_together = g_news = false;
}

bool PrizesOpen() { return PrizeCode::g_ring && PrizeCode::Valid(::Memory::Read32(PrizeCode::kStateAt)); }

void PrizesPlaces(bool common) {
    using namespace PrizeCode;
    static std::vector<std::array<uint32_t, 3>> before;
    if (!common) { for (const auto& [at, u, alpha] : before) { Mem::Write32(at + 8, u); Mem::Write32(at + 0x10, alpha); } before.clear(); g_places.clear(); return; }
    const uint32_t list = Mem::Read32(kSpritesAt), summary = Mem::Read32(kSummaryAt);
    if (!PrizesOpen() || !g_together || !Valid(list) || !Valid(summary)) return;
    const auto number = [](uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; };
    for (uint32_t i = 0; i < std::min<uint32_t>(Mem::Read16(list), 64); ++i) {
        const uint32_t at = list + 8 + i * 0x40;                   // Sprt2: a leaf with a number, 56 wide, one beside the other
        if (Mem::Read32(at + 0x1C) != uint32_t(kArtLeaf) || Mem::Read16(at + 4) != 0x38 || number(at + 0xC) != 0) continue;
        const uint32_t person = Person(summary, int(number(at + 8) / 0x38));
        if (!person) continue;
        const auto it = std::find_if(g_plan.order.begin(), g_plan.order.end(), [&](const Turn& t) { return t.pc == g_me && t.slot == int(Mem::Read32(person + kSlot)); });
        if (it == g_plan.order.end()) continue;
        const int place = int(it - g_plan.order.begin());
        before.push_back({at, Mem::Read32(at + 8), Mem::Read32(at + 0x10)});
        const float u = float(std::min(place, 3) * 0x38), alpha = number(at + 0x10);
        uint32_t v;
        std::memcpy(&v, &u, 4);
        Mem::Write32(at + 8, v);
        if (place < 4) continue;                                   // the picture ends with four
        Mem::Write32(at + 0x10, 0);
        g_places.push_back({float(Short(at)) + number(at + 0x30) + 28, float(Short(at + 2)) + number(at + 0x34) + 8, alpha, place + 1});
    }
}

void PrizesDraw(Painter& p) {
    using namespace PrizeCode;
    const uint32_t state = Mem::Read32(kStateAt), places = Mem::Read32(kPlacesAt);
    for (const Place& n : g_places) p.Centered(n.x, n.y, std::to_string(n.number), kGold, 1, n.alpha);
    if (!g_ring || !g_together || !Valid(state) || !Valid(places) || Short(state + kPhase) != kChoosing) return;
    const uint32_t window = Mem::Read32(kWindowAt);                // "Cancel item selection?" is in front of the marks
    if (g_plan.rule == kOneEach && Valid(window) && Short(window + 10) == kNoWindow) for (const auto& [pc, side] : g_friends) for (const auto& [slot, prize] : side.picks) if (prize >= 0) {
        float at[2];
        for (uint32_t k = 0; k < 2; ++k) { const uint32_t v = Mem::Read32(places + 8 + uint32_t(prize) * 8 + k * 4); std::memcpy(&at[k], &v, 4); }
        p.Image(kArtTaken, at[0] + 28, at[1] + 20, 56, 64, 0, 0);
    }
    if (g_line.empty()) return;
    p.Text(-200, -200, " ", kCream, 0.8f);
    const float w = p.Width(g_line, 0.8f) + 32;
    p.Shade(420 - w / 2, 396, w, 30, 0.7f);
    p.Line(420, 411, g_line, kGold, 0.8f, 0.5f);
}

} // namespace FfccOnline

using namespace FfccOnline;

extern "C" void online_bossartifact_8001440c(CpuContext* ctx) {
    if (PrizeCode::g_drawing || !FfccOnlineTravelling()) func_8001440C(ctx); else PrizeCode::Begin(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8001440C, online_bossartifact_8001440c, "online_bossartifact_8001440c");

extern "C" void online_createbonus_8013d59c(CpuContext* ctx) {
    using namespace PrizeCode;
    func_8013D59C(ctx);
    LooksFaces();
    LooksLoot();
    if (!g_ring) return;
    g_mine.ring = true;
    Tell(Json().Set("a", g_area).Set("L", "done"));                // for the server's log, also from somebody who travels alone
    if (!g_together) return;
    Rank();
    Say();
}
REGISTER_NATIVE_FUNCTION_AS(0x8013D59C, online_createbonus_8013d59c, "online_createbonus_8013d59c");

extern "C" void online_destroybonus_8013d410(CpuContext* ctx) {
    using namespace PrizeCode;
    func_8013D410(ctx);
    if (!g_ring) return;
    g_ring = g_mine.ring = false;
    g_from = SceneName();
    g_over = true;                                                 // nothing more to tell until the next level
    g_line.clear();
}
REGISTER_NATIVE_FUNCTION_AS(0x8013D410, online_destroybonus_8013d410, "online_destroybonus_8013d410");

extern "C" void online_choose_8013473c(CpuContext* ctx) { PrizeCode::Choose(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8013473C, online_choose_8013473c, "online_choose_8013473c");

#endif // RECOMP_PROJECT_FFCC
