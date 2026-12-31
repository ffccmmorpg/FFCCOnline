#include "online_options.h"
#include "online_bot.h"
#include "online_draw.h"
#include "online_looks.h"
#include "online_menu.h"
#include "online_people.h"
#include "../ffcc_smooth.h"
#include "../ffcc_controls.h"
#include "../ffcc_menus.h"

#include "memory.h"

#include <algorithm>
#include <array>
#include <utility>

#if defined(RECOMP_PROJECT_FFCC)

bool FfccOnlineTravelling();

namespace FfccOnline {
namespace OptionsCode {

enum Row { kLimit, kPrizes, kLootRow, kMoogleRow, kCircle };
constexpr std::array<int, 3> kPercent = {100, 125, kWidestCircle};
std::string Percent(int v) { return v == 100 ? "Original" : std::to_string(v) + "%"; }

struct {
    bool open = false, letGo = false;       // letGo: closed, but its last button is still held
    bool mine = false;                      // this player is the host
    int cursor = 0, heldFor = 0;
    uint16_t before = 0;
    int sound = 0;
    bool toLooks = false;                   // that page comes next
    Caravan draft;
    Pending pending;
    std::string trouble;
} g_page;

bool OnLine() { const View v = Look(); return v.connected && v.joined; }
bool IsHost(const View& v) { return std::any_of(v.members.begin(), v.members.end(), [](const Member& m) { return m.head && Mine(m); }); }

constexpr uint32_t kFirstPad = 0x80244140u + 4, kPadStep = 0x54;
constexpr uint16_t kZ = 0x10;
void PadOff() {
    for (const uint32_t pad : {kFirstPad, kFirstPad + 4 * kPadStep}) for (uint32_t at = 0; at < 0x34; at += 2) ::Memory::Write16(pad + at, 0);
}
uint16_t PadNow() {
    const int8_t x = int8_t(::Memory::Read8(kFirstPad + 0x14)), y = int8_t(::Memory::Read8(kFirstPad + 0x15));
    return uint16_t(::Memory::Read16(kFirstPad) | (x < -40 ? kLeft : x > 40 ? kRight : 0) | (y < -40 ? kDown : y > 40 ? kUp : 0));
}
void ClosePage() { g_page.open = false; g_page.letGo = true; g_page.sound = 3; }
int Rows() { return kOptions + (LooksThere() && OnMap() ? 1 : 0); }      // the last one leads to the looks, which are not the caravan's

void PageInput(uint16_t p) {
    if (g_page.pending) {
        const Result r = Poll(g_page.pending);
        if (r.state == Result::Waiting) return;
        g_page.pending.reset();
        if (r.state == Result::Done) { ClosePage(); return; }
        g_page.toLooks = false;
        g_page.trouble = r.error; g_page.sound = 4;
        TakeOptions(g_page.draft, OptionsNow());
        return;
    }
    const View v = Look();
    g_page.mine = v.connected && v.joined && IsHost(v);
    if (!g_page.mine) TakeOptions(g_page.draft, OptionsNow());
    if (p) g_page.trouble.clear();
    if (p & (kUp | kDown)) { g_page.cursor = (g_page.cursor + (p & kDown ? 1 : Rows() - 1)) % Rows(); g_page.sound = 1; }
    else if (g_page.cursor == kOptions && (p & (kLeft | kRight))) return;
    else if (g_page.cursor != kOptions && (p & (kLeft | kRight | kA))) g_page.sound = g_page.mine && OptionStep(g_page.draft, g_page.cursor, p & kLeft ? -1 : 1) ? 1 : 4;
    else if (p & (kA | kB | kStart | kZ)) {
        g_page.toLooks = (p & kA) != 0;
        if (g_page.mine && !SameOptions(g_page.draft, OptionsNow())) g_page.pending = ChangeOptions(g_page.draft); else ClosePage();
    }
}
} // namespace OptionsCode

const char* OptionName(int row) {
    static constexpr const char* names[kOptions] = {"Players", "Prizes", "Loot", "Moogle", "Chalice's circle"};
    return names[row];
}
std::string OptionValue(const Caravan& c, int row) {
    using namespace OptionsCode;
    switch (row) {
    case kLimit: return c.limit == 2 ? "2" : "Up to " + std::to_string(c.limit);
    case kPrizes: return c.prizes == kShared ? "Shared" : "One each";
    case kLootRow: return c.loot ? "One each" : "Shared";
    case kMoogleRow: return !c.moogle ? "Off" : FastMoogle(c) ? "Fast" : "Standard";
    default: return Percent(c.circle);
    }
}
std::string OptionHelp(const Caravan& c, int row) {
    using namespace OptionsCode;
    switch (row) {
    case kLimit: return "How many may play together, those on one PC included.";
    case kPrizes: return c.prizes == kShared ? "After a level, several players may choose the same prize." : "After a level you choose in turn. Each prize goes to one player.";
    case kLootRow: return c.loot ? "Every PC gets its own. Artefacts and quest items go to whoever is first." : "What monsters and chests drop goes to whoever is first.";
    case kMoogleRow: return !c.moogle ? "He stays away. One of you has to carry the chalice." : FastMoogle(c) ? "He carries the chalice, keeps up with your group and stops right in its middle." : "He carries the chalice and follows the host, as in the original game.";
    default: return "How far the chalice keeps the miasma away.";
    }
}
bool OptionStep(Caravan& c, int row, int by) {
    using namespace OptionsCode;
    const auto percent = [by](int& v) {
        const int n = int(kPercent.size()), at = int(std::lower_bound(kPercent.begin(), kPercent.end() - 1, v) - kPercent.begin());
        v = kPercent[size_t((at + by + n) % n)];
    };
    switch (row) {
    case kLimit: c.limit = 2 + (c.limit - 2 + by + 3) % 3; break;
    case kPrizes: c.prizes ^= 1; break;
    case kLootRow: c.loot ^= 1; break;
    case kMoogleRow: {
        const int now = !c.moogle ? 0 : FastMoogle(c) ? 2 : 1, next = (now + by + 3) % 3;
        c.moogle = next != 0; c.pace = next == 2 ? 200 : 100;
        break;
    }
    default: percent(c.circle); break;
    }
    return true;
}
bool SameOptions(const Caravan& a, const Caravan& b) {
    return a.limit == b.limit && a.prizes == b.prizes && a.loot == b.loot && a.moogle == b.moogle && a.circle == b.circle && a.pace == b.pace;
}
void TakeOptions(Caravan& to, const Caravan& from) {
    to.limit = from.limit; to.prizes = from.prizes; to.loot = from.loot; to.moogle = from.moogle; to.circle = from.circle; to.pace = from.pace;
}

const Caravan& OptionsNow() {
    static const Caravan original;
    return FfccOnlineTravelling() ? CurrentJourney().caravan : original;
}

void OptionsFrame() {
    using namespace OptionsCode;
    static int wait = 0;
    if (!FfccOnlineTravelling()) { g_page.open = g_page.letGo = false; g_page.pending.reset(); return; }
    if (++wait % 5 != 0) return;
    const View v = Look();
    Caravan& now = CurrentJourney().caravan;
    if (!v.connected || !v.joined || SameOptions(now, v.caravan)) return;
    std::string news;
    for (int i = 0; i < kOptions; ++i)
        if (const std::string value = OptionValue(v.caravan, i); value != OptionValue(now, i)) news += (news.empty() ? "" : ", ") + std::string(OptionName(i)) + ": " + value;
    TakeOptions(now, v.caravan);
    ShowNotice(news, 5);
}

void OptionsPads(CpuContext* ctx, bool may) {
    using namespace OptionsCode;
    const uint16_t held = PadNow(), down = uint16_t(held & ~g_page.before);
    g_page.heldFor = held && held == g_page.before ? g_page.heldFor + 1 : 0;
    g_page.before = held;
    if (g_page.letGo) {
        if (held) { PadOff(); return; }
        g_page.letGo = false;
        if (std::exchange(g_page.toLooks, false)) LooksOpen(ctx, 0);
        return;
    }
    if (!g_page.open) {
        if (!may || !(down & kZ)) return;
        g_page.open = true; g_page.cursor = 0; g_page.sound = 2; g_page.trouble.clear(); g_page.toLooks = false;
        g_page.draft = OptionsNow();
        g_page.mine = false;
    } else PageInput(uint16_t(down | (g_page.heldFor > 8 && g_page.heldFor % 3 == 0 ? held & (kUp | kDown) : 0)));
    PadOff();
}

std::string BotOptions() {
    using namespace OptionsCode;
    Json rows = Json::List();
    if (g_page.open) for (int i = 0; i < kOptions; ++i) rows.Add(OptionValue(g_page.draft, i));
    return Json().Set("open", g_page.open).Set("cursor", int64_t(g_page.cursor)).Set("mine", g_page.mine).Set("busy", bool(g_page.pending)).Set("rows", std::move(rows)).Dump();
}

void OptionsDraw(CpuContext* ctx, bool invite) {
    using namespace OptionsCode;
    if (g_page.sound && !FfccSmooth::Drawing()) PlaySound(ctx, std::exchange(g_page.sound, 0));
    if (!g_page.open && !invite) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);                 // the game leaves its font in another mode; measure in ours
    if (!g_page.open) {
        const std::string words = FfccControls::Hint("Z: Caravan options", 0);
        const float w = p.Width(words, 0.6f) + 20;
        const float x = FfccMenus::WholeScreen() ? 608 - w / 2 : 320;      // beside what the menu says there
        p.Shade(x - w / 2, 426, w, 20, 0.6f);
        p.Line(x, 436, words, kCream, 0.6f, 0.5f);
        return;
    }
    // Only our own shapes: the menus' artwork is not loaded in a level.
    const float more = float(Rows() - kOptions) * 28;
    p.Shade(70, 84, 500, 280 + more, 0.88f);
    p.Line(320, 108, "Caravan Options", kGold, 1, 0.5f);
    for (int i = 0; i < Rows(); ++i) {
        const float y = 144 + float(i) * 28;
        const bool here = i == g_page.cursor;
        if (here) p.Shade(84, y - 13, 472, 26, 0.6f);
        p.Line(100, y, i < kOptions ? OptionName(i) : "Mimic", here ? kGold : kCream, 0.8f);
        if (i == kOptions) { p.Line(420, y, "Choose", kCream, 0.8f, 0.5f); continue; }
        const std::string value = OptionValue(g_page.draft, i);
        p.Line(420, y, here && g_page.mine ? "< " + value + " >" : value, g_page.mine ? kCream : kGrey, 0.8f, 0.5f);
    }
    const auto fit = [&](float y, const std::string& s, int tint) { p.Line(320, y, s, tint, std::min(0.65f, 0.65f * 476 / std::max(1.0f, p.Width(s, 0.65f))), 0.5f); };
    if (g_page.cursor == kOptions) {
        fit(314 + more, "Another look for your character, or somebody else's. Moogles know how, too.", kCream);
        fit(342 + more, FfccControls::Hint("A: Choose   B: Back", 0), kGold);
        return;
    }
    fit(314 + more, g_page.trouble.empty() ? OptionHelp(g_page.draft, g_page.cursor) : g_page.trouble, g_page.trouble.empty() ? kCream : kGold);
    fit(342 + more, g_page.pending ? "One moment..." : g_page.mine ? FfccControls::Hint("LEFT, RIGHT: Change   B: Done", 0) : FfccControls::Hint(OnLine() ? "Only the caravan's host can change these.   B: Back" : "This needs the connection to the server.   B: Back", 0), kGold);
}

} // namespace FfccOnline

#endif // RECOMP_PROJECT_FFCC
