// The online menus: Local / Online -> servers -> this PC's caravans (or the open ones) -> characters -> the caravan's camp.
#include "../ffcc_rate.h"
#include "../ffcc_smooth.h"
#include "online_make.h"
#include "online_slots.h"
#include "online_menu.h"
#include "online_bot.h"
#include "online_options.h"
#include "online_draw.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <ctime>
#include <functional>
#include <mutex>
#include <utility>

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccOnline {
namespace {

using Clock = std::chrono::steady_clock;

const char* const kTribes[4] = {"Clavat", "Lilty", "Yuke", "Selkie"};
constexpr int kRows = 5;                               // rows a list shows at once

enum class Page { Closed, Mode, Servers, Caravans, OpenCaravans, NewCaravan, Characters, NewCharacter, Camp, Companion, Options };

// ---- the text field: a letter grid for controllers, and the keyboard types straight into it
const char* const kLetters[] = {"ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "abcdefghijklm", "nopqrstuvwxyz", "0123456789.-:", "!?&'+,/()_@#*"};
constexpr int kLetterRows = 6, kLetterColumns = 13;
struct Field {
    bool open = false, secret = false, mayBeEmpty = false;
    std::string title, text;
    size_t limit = 0;
    int row = 0, column = 0;
    std::function<void(const std::string&)> done;
};

struct Dialog {
    bool open = false;
    std::string text;
    bool question = false;
    int choice = 1;
    std::function<void()> yes, no;
};

struct State {
    Page page = Page::Closed;
    int cursor = 0, top = 0;
    std::vector<std::pair<Page, int>> back;

    std::vector<SavedServer> servers;
    SavedServer server;
    Clock::time_point nextCheck{}, nextList{};
    int listNumber = 0;             // the server list that is shown

    std::string newPassword;
    Caravan fresh;                                     // the one that is being created
    Caravan options;                                   // as the page shows them

    std::vector<Character> characters;
    Character draft;
    Caravan caravan;
    std::string password;
    std::vector<Caravan> own;                          // the ones on this PC

    std::string busy;
    Clock::time_point busySince{};
    bool quiet = false;                                // nothing is shown while the answer comes at once
    Pending pending;
    std::function<void(const Result&)> then;

    Field field;
    Dialog dialog;
    int sound = 0;
    Choice choice = Choice::None;

    int player = 0;                                    // local roster: who is making a character, among whom
    int slot = 0;                                      // on the map: the place in the caravan
    int place = -1;                                    // in camp: the empty place that was chosen
    std::function<void(const Character*)> made;
    bool together = false;                             // in camp since before the host set out: we go along by ourselves
    bool going = false;                                // and are doing so
    int gettingReady = 0;                              // what the caravan was told: the player choosing a character
    uint16_t making = 0;                               // pressed since the game's own creation screen looked

};
State g;
Journey g_journey;

std::mutex g_keyLock;
std::vector<std::pair<int, uint32_t>> g_keys;
std::atomic<bool> g_typing{false};

void Say(const std::string& text) { g.dialog = Dialog(); g.dialog.open = true; g.dialog.text = text; g.sound = 4; }
void Ask(const std::string& text, std::function<void()> yes) {
    g.dialog = Dialog(); g.dialog.open = true; g.dialog.question = true; g.dialog.text = text; g.dialog.yes = std::move(yes); g.sound = 2;
}
void Go(Page page) { g.back.emplace_back(g.page, g.cursor); g.page = page; g.cursor = g.top = 0; g.sound = 2; }
void Back() {
    if (g.back.empty()) { g.page = Page::Closed; }
    else { g.page = g.back.back().first; g.cursor = g.back.back().second; g.back.pop_back(); g.top = std::max(0, g.cursor - kRows + 1); }
    g.sound = 3;
}
void OpenField(const std::string& title, const std::string& text, size_t limit, bool secret, bool mayBeEmpty, std::function<void(const std::string&)> done) {
    { std::lock_guard lock(g_keyLock); g_keys.clear(); }
    g.field = Field{true, secret, mayBeEmpty, title, text, limit, 0, 0, std::move(done)};
    g_typing = true;
    g.sound = 2;
}
void CloseField() { g.field.open = false; g_typing = false; }
void WaitFor(const std::string& text, Pending p, std::function<void(const Result&)> then) { g.busy = text; g.busySince = Clock::now(); g.quiet = false; g.pending = std::move(p); g.then = std::move(then); }
bool WaitedFor(int ms) { return Clock::now() - g.busySince > std::chrono::milliseconds(ms); }
bool Quiet() { return g.quiet && g.pending && !WaitedFor(400); }

bool Step(int& value, int count, uint16_t pressed, uint16_t less, uint16_t more) {
    if (count <= 1 || !(pressed & (less | more))) return false;
    value = (value + (pressed & more ? 1 : count - 1)) % count;
    g.sound = 1;
    return true;
}
void MoveInList(int count, uint16_t pressed) {
    g.cursor = std::clamp(g.cursor, 0, std::max(0, count - 1));
    Step(g.cursor, count, pressed, kUp, kDown);
    g.top = std::clamp(g.top, std::max(0, g.cursor - kRows + 1), g.cursor);
}

// The game's page with eight places, two rows of four. Past the last column comes the next page.
constexpr int kPlaces = 8;
void MoveInPlaces(int pages, uint16_t pressed) {
    int page = g.cursor / kPlaces, row = g.cursor % kPlaces / 4, column = g.cursor % 4;
    const int before = g.cursor;
    if (pressed & (kUp | kDown)) row ^= 1;
    if (pressed & kLeft && --column < 0) { column = 3; --page; }
    if (pressed & kRight && ++column > 3) { column = 0; ++page; }
    if (pressed & kTriggerL) --page;
    if (pressed & kTriggerR) ++page;
    page = (page + pages) % pages;
    g.cursor = page * kPlaces + row * 4 + column;
    if (g.cursor != before) g.sound = 1;
}
int Pages(size_t characters) { return int(characters) / kPlaces + 1; }      // there is always an empty place

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(' ') - a + 1);
}
std::string Count(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
std::string Ago(int64_t when) {
    const int64_t days = (int64_t(std::time(nullptr)) - when) / 86400;
    return days <= 0 ? "played today" : days == 1 ? "played yesterday" : "played " + std::to_string(days) + " days ago";
}

// ---- the others on this PC. They belong to player 1's character, as in the game's own save: up to eight in one record.
constexpr size_t kRecord = 0x9C0, kRecords = 8;        // Mc::CharaDat
uint32_t Number(const std::vector<uint8_t>& d, size_t at, int bytes) { uint32_t v = 0; for (int i = 0; i < bytes; ++i) v = v << 8 | d[at + size_t(i)]; return v; }
std::vector<Character> Roster() {
    const Character& own = g_journey.who;
    std::vector<Character> out;
    if (own.data.size() == kRecord * kRecords + 16) {
        for (size_t i = 0; i < kRecords; ++i) {
            const size_t at = i * kRecord;
            if (!InRecord(own.data, int(i)) || own.data[at + 0x8C0]) continue;        // 0x8C0: away, on somebody else's memory card
            Character c;
            for (size_t n = 0; n < kNameBytes && own.data[at + 0xF0 + n]; ++n) c.name += char(own.data[at + 0xF0 + n]);
            c.name = PlainName(c.name);
            c.slot = int(i);
            c.tribe = int(Number(own.data, at + 0x2E, 2)) & 3; c.gender = int(Number(own.data, at + 0x30, 2)) & 1;
            c.look = int(Number(own.data, at + 0x32, 2)) & 3; c.trade = int(Number(own.data, at + 0x8BC, 4)) & 7;
            out.push_back(std::move(c));
        }
    } else { out.push_back(own); out.back().slot = 0; }
    for (const Character& m : own.mates) if (!InRecord(own.data, m.slot)) out.push_back(m);
    return out;
}
bool Taken(int slot) { return std::find(g_journey.party.begin(), g_journey.party.end(), slot) != g_journey.party.end(); }
std::vector<Character> Free() { std::vector<Character> all = Roster(); std::erase_if(all, [](const Character& c) { return Taken(c.slot); }); return all; }
std::vector<Character> Companions() {              // players 2 to 4 of this PC
    std::vector<Character> out;
    for (const Character& c : Roster()) for (size_t i = 1; i < 4; ++i) if (g_journey.party[i] == c.slot) out.push_back(c);
    return out;
}
void TellCamp() { g.gettingReady = MenuPlayer(); CampPlayers(Companions(), g.gettingReady); }
void ComeAlong(int player, int slot) { g_journey.party[size_t(player)] = slot; TellCamp(); g.sound = 11; }

// ---- steps between the pages
bool Bundled(const std::string& address) {
    for (const SavedServer& s : BundledServers()) if (s.address == address) return true;
    return false;
}
void EnterServers() {           // the ones that come with the game first, then the player's own
    g.listNumber = ServerListNumber();
    g.servers = BundledServers();
    for (const SavedServer& s : LoadServers()) if (!Bundled(s.address)) g.servers.push_back(s);
    for (const SavedServer& s : g.servers) CheckServer(s.address);
    g.nextCheck = Clock::now() + std::chrono::seconds(5);
}
void RememberServer(const std::string& address, const std::string& name) {      // the last used one comes first
    if (Bundled(address)) return;
    std::vector<SavedServer> list = LoadServers();
    std::erase_if(list, [&](const SavedServer& s) { return s.address == address; });
    list.insert(list.begin(), {name, address});
    SaveServers(list);
}
void EnterCaravans(const SavedServer& s, std::function<void()> then = nullptr) {
    g.server = s;
    WaitFor("Travelling to the server...", Connect(s.address), [then](const Result& r) {
        if (r.state != Result::Done) { Say(r.error); return; }
        const ServerStatus status = StatusOf(g.server.address);
        if (!status.name.empty()) g.server.name = status.name;
        RememberServer(g.server.address, g.server.name);
        g.nextList = Clock::now() + std::chrono::seconds(4);
        g.own = LoadCaravans();
        Go(Page::Caravans);
        g.back.back().second = 0;
        if (then) then();
    });
}
void EnterCharacters(const Caravan& c, const std::string& password = "") {      // with a place in the caravan from here on
    g.password = password;
    WaitFor("Asking for a place...", HoldPlace(c, password), [c, password](const Result& r) {
        if (r.state == Result::NeedPassword) {
            OpenField("Password of " + c.name, "", 24, true, false, [c](const std::string& p) { EnterCharacters(c, p); });
        } else if (r.state != Result::Done) { g.password.clear(); Say(r.error); }
        else {
            g.caravan = c;
            g.characters = LoadCharacters();
            Go(Page::Characters);
        }
    });
}
bool Full(const Caravan& c) { return c.players >= c.limit; }
std::string Places(const Caravan& c) { return std::to_string(std::max(0, c.players)) + "/" + std::to_string(c.limit) + " players"; }
void EnterCamp() {
    const std::vector<Character> all = Roster();
    g_journey.party = {all.empty() ? 0 : all.front().slot, -1, -1, -1};
    TellCamp();
    g.together = Look().caravan.party == 0;
    Go(Page::Camp);
    g.sound = 11;
}
void Join(const Character& who, const std::string& password) {
    WaitFor("Joining the caravan...", JoinCaravan(g.caravan, who, password), [who](const Result& r) {
        if (r.state == Result::NeedPassword) {
            OpenField("Password of " + g.caravan.name, "", 24, true, false, [who](const std::string& p) { Join(who, p); });
        } else if (r.state != Result::Done) {
            g.password.clear();
            Say(r.error);
        } else {
            g_journey.who = who;
            SaveCharacter(who);                        // the last used one comes first
            EnterCamp();
            if (r.putAway) Say("The caravan goes on with the host's progress (year " + std::to_string(r.theirs.year) + "). Yours (year " + std::to_string(r.mine.year) +
                               ") becomes a backup when you set out. To play yours, be the first in the camp.");
        }
    });
}
void Leave() { LeaveCaravan(); g.password.clear(); while (g.page != Page::Caravans && g.page != Page::Closed) Back(); g.cursor = 0; g.own = LoadCaravans(); }

// ---- input per page
void InputMode(uint16_t p) {
    Step(g.cursor, 2, p, kUp | kLeft, kDown | kRight);
    if (p & kB) { Back(); return; }
    if (!(p & (kA | kStart))) return;
    if (g.cursor == 1) { Go(Page::Servers); EnterServers(); }
    else { g.choice = Choice::Local; g.page = Page::Closed; }
}

void InputServers(uint16_t p) {
    const int count = int(g.servers.size());
    MoveInList(count, p);
    if (p & kB) { Back(); return; }
    if (g.cursor >= count) return;                  // an empty servers.txt
    const SavedServer server = g.servers[size_t(g.cursor)];
    if (p & kStart) {
        if (server.bundled) { Say("This server comes with the game."); return; }
        Ask("Remove this server from the list?\nYour caravans stay on this PC.", [address = server.address] {
            std::vector<SavedServer> list = LoadServers();
            std::erase_if(list, [&](const SavedServer& s) { return s.address == address; });
            SaveServers(list);
            EnterServers();
            g.cursor = std::clamp(g.cursor, 0, std::max(0, int(g.servers.size()) - 1));
        });
    } else if (p & kA) {
        const ServerStatus s = StatusOf(server.address);
        if (const std::string why = WhyNot(s); !why.empty()) Say(why);
        else if (s.state == ServerStatus::Offline) Say("This server does not answer right now. Please try again later.");
        else EnterCaravans(server);
    }
}

void InputCaravans(uint16_t p) {
    const int count = int(g.own.size());
    MoveInList(count + 2, p);
    if (p & kB) { Disconnect(); Back(); EnterServers(); return; }
    if (p & kStart && g.cursor < count) {
        const Caravan c = g.own[size_t(g.cursor)];
        Ask("Delete " + c.name + " from this PC?\nOther members keep their copies, and your characters stay.", [c] {
            if (!DeleteCaravan(c.id)) Say("The caravan could not be deleted.");
            g.own = LoadCaravans();
        });
        return;
    }
    if (!(p & kA)) return;
    if (g.cursor < count) EnterCharacters(g.own[size_t(g.cursor)]);
    else if (g.cursor == count) { g.nextList = Clock::now(); Go(Page::OpenCaravans); }
    else { g.newPassword.clear(); g.fresh = Caravan(); Go(Page::NewCaravan); }
}

void InputOpenCaravans(uint16_t p) {
    const View v = Look();
    const int count = int(v.caravans.size());
    MoveInList(count, p);
    if (p & kB) { Back(); return; }
    if (p & kA && g.cursor < count) EnterCharacters(v.caravans[size_t(g.cursor)]);
}

void InputNewCaravan(uint16_t p) {
    Step(g.cursor, 5, p, kUp, kDown);
    if (p & kB) { Back(); return; }
    if (g.cursor == 1 && Step(g.fresh.crest, 4, p, kLeft, kRight)) return;
    if (!(p & kA)) return;
    if (g.cursor == 0) OpenField("Caravan name", g.fresh.name, 14, false, false, [](const std::string& t) { g.fresh.name = Trim(t); g.cursor = 1; });
    else if (g.cursor == 1) { g.fresh.crest = (g.fresh.crest + 1) % 4; g.sound = 1; }
    else if (g.cursor == 2) OpenField("Password (empty: everyone may join)", g.newPassword, 24, true, true, [](const std::string& t) { g.newPassword = t; g.cursor = 3; });
    else if (g.cursor == 3) { g.options = g.fresh; Go(Page::Options); }
    else if (g.fresh.name.empty()) Say("Give your caravan a name first.");
    else WaitFor("Creating the caravan...", CreateCaravan(g.fresh, g.newPassword), [](const Result& r) {
        if (r.state != Result::Done) { Say(r.error); return; }
        Back();
        g.own = LoadCaravans();
        g.cursor = 0;
        EnterCharacters(r.mine);
    });
}

void InputCharacters(uint16_t p) {
    const int count = int(g.characters.size());
    MoveInPlaces(Pages(g.characters.size()), p);
    if (p & kB) { FreePlace(); Back(); return; }
    if (p & kStart && g.cursor < count) {
        const Character c = g.characters[size_t(g.cursor)];
        Ask("Say farewell to " + c.name + "?\nThis removes the character from this PC.", [c] { DeleteCharacter(c.uid); g.characters = LoadCharacters(); g.cursor = std::min(g.cursor, Pages(g.characters.size()) * kPlaces - 1); });
    } else if (p & kA) {
        if (g.cursor < count) Join(g.characters[size_t(g.cursor)], g.password);
        else { g.draft = Character(); Go(Page::NewCharacter); }
    }
}

void FinishLocal(const Character* c) {
    const auto made = std::move(g.made);
    const int sound = c ? 11 : 3;
    g.made = nullptr;
    if (!g.back.empty()) { Back(); g.sound = sound; made(c); return; }     // in camp
    g = State();
    g.sound = sound;
    made(c);
}

void SaveDraft() {
    g.draft.uid = RandomHex(16);
    if (!SaveCharacter(g.draft)) { Say("The character could not be saved to this PC."); return; }
    g.characters = LoadCharacters();
    const Character who = g.draft;
    Back();
    g.cursor = 0;
    Join(who, g.password);
    g.quiet = true;                 // from the creation screen straight to the camp
}
void InputNewCharacter(uint16_t p) { g.making |= p; }          // the game's own screen, online_make.cpp

// Only the host sets out. Once friends are on the way, everybody else joins them, wherever they are; a host who is in camp
// while friends travel has both ways.
struct Ways { bool join = false, setOut = false; };
} // namespace
bool Mine(const Member& m) {
    const Character& me = g_journey.who;
    if (const std::string id = MyMember(); !id.empty() && !m.id.empty()) return m.online && m.id == id;       // two may look and be called the same
    return m.online && m.name == me.name && m.tribe == me.tribe && m.gender == me.gender && m.look == me.look && m.trade == me.trade;
}
namespace {
Ways CampWays(const View& v) {
    const auto me = std::find_if(v.members.begin(), v.members.end(), Mine);
    const bool host = me != v.members.end() && me->head;
    return {host ? !v.caravan.where.empty() || v.caravan.opening : v.caravan.party > 0, host};
}

// Whoever is in camp when the host sets out goes along without pressing anything. Soon: the host is still loading, or is asked
// whether to watch the opening, which everybody then does. Who comes to the camp later chooses for themselves.
enum class Along { No, Soon, Now };
Along WithHost(const View& v) {
    const Caravan& c = v.caravan;
    if (!g.together || !c.party || CampWays(v).setOut) return Along::No;
    return c.onMap || c.opening || !c.where.empty() ? Along::Now : Along::Soon;
}

// The options of the caravan that is being created, or of the one whose camp this is.
bool ForNew() { return !g.back.empty() && g.back.back().first == Page::NewCaravan; }
bool MayChange() { return ForNew() || CampWays(Look()).setOut; }
void InputOptions(uint16_t p) {
    const bool may = MayChange();
    if (!may) TakeOptions(g.options, Look().caravan);
    if (p & (kUp | kDown)) Step(g.cursor, kOptions, p, kUp, kDown);
    else if (p & (kLeft | kRight | kA)) g.sound = may && OptionStep(g.options, g.cursor, p & kLeft ? -1 : 1) ? 1 : 4;
    if (!(p & (kB | kStart))) return;
    if (ForNew()) { TakeOptions(g.fresh, g.options); Back(); return; }
    if (!may || SameOptions(g.options, Look().caravan)) { Back(); return; }
    WaitFor("Changing the options...", ChangeOptions(g.options), [](const Result& r) {
        if (r.state == Result::Done) { Back(); return; }
        TakeOptions(g.options, Look().caravan);
        Say(r.error);
    });
}

void Depart();
void InputCamp(uint16_t p) {
    const View v = Look();
    if (!v.caravan.party) g.together = true;
    const Along along = WithHost(v);
    if (along == Along::Now) { g.together = false; g.going = g_journey.join = true; Depart(); return; }
    if (p & kY) { g.options = Look().caravan; Go(Page::Options); return; }
    const Ways ways = CampWays(v);
    if (!ways.join || !ways.setOut) g.cursor = 0;
    else if (p & (kUp | kDown)) { g.cursor = g.cursor ? 0 : 1; g.sound = 1; return; }
    if (p & kB) { Ask("Leave the caravan's camp?", [] { Leave(); }); return; }
    if (!(p & (kA | kStart)) || (!ways.join && !ways.setOut) || along == Along::Soon) return;
    g_journey.join = ways.join && g.cursor == 0;
    for (const Member& m : v.members) {
        if (!m.online || m.ready <= 0) continue;
        Ask("Player " + std::to_string(m.ready + 1) + " on " + m.name + "'s PC is still getting ready. Go without them? They follow as soon as they are ready.", Depart);
        return;
    }
    Depart();
}
void Depart() {
    WaitFor("Getting the caravan ready...", SetOut(), [](const Result& r) {
        if (r.state != Result::Done) { g.going = false; Say(r.error); return; }
        g_journey.caravan = Look().caravan;
        TakeOptions(g_journey.caravan, r.mine);
        g_journey.progress = r.data;
        const auto go = [](bool opening) { g_journey.opening = opening; g.choice = Choice::SetOut; g.sound = 11; };
        if (!r.data.empty() || g_journey.join) { go(r.data.empty() && g_journey.caravan.opening); return; }
        Ask("This caravan has no saved progress yet and starts from the beginning. Watch the opening?", [go] { go(true); });
        g.dialog.no = [go] { go(false); };
        g.dialog.choice = 0;
    });
}

int FreeSlot() {
    const std::vector<Character> all = Roster();
    int slot = 1;
    while (slot < int(kRecords) && (InRecord(g_journey.who.data, slot) || std::any_of(all.begin(), all.end(), [&](const Character& o) { return o.slot == slot; }))) ++slot;
    return slot;
}
int NewSlot() {                     // where they chose to stand, or else the first free place
    const std::vector<Character> all = Roster();
    const bool good = g.place > 0 && g.place < int(kRecords) && !InRecord(g_journey.who.data, g.place) &&
                      std::none_of(all.begin(), all.end(), [](const Character& o) { return o.slot == g.place; });
    return good ? g.place : FreeSlot();
}
void MakeCompanion(int place) {
    g.place = place;
    if (NewSlot() >= int(kRecords)) { Say("Eight characters belong to " + g_journey.who.name + "'s party already."); return; }
    Go(Page::NewCharacter);
    g.made = [player = g.player](const Character* c) {
        if (!c) return;
        Character who = *c;
        who.slot = NewSlot();
        if (who.slot >= int(kRecords)) { Say("There is no room for another character."); return; }
        std::erase_if(g_journey.who.mates, [&](const Character& m) { return m.slot == who.slot; });
        g_journey.who.mates.push_back(who);
        if (g.page == Page::Companion) Back();
        ComeAlong(player, who.slot);
        if (!SaveCharacter(g_journey.who)) Say("The character could not be saved to this PC.");
    };
}
void InputCompanion(uint16_t p) {
    MoveInPlaces(1, p);
    if (p & kB) { Back(); return; }
    if (!(p & kA)) return;
    const std::vector<Character> all = Roster();
    const int slot = g.cursor;
    if (std::any_of(all.begin(), all.end(), [&](const Character& c) { return c.slot == slot; })) {
        if (Taken(slot)) { g.sound = 4; return; }
        Back();
        ComeAlong(g.player, slot);
    } else if (InRecord(g_journey.who.data, slot)) Say("This character is away on another memory card.");
    else MakeCompanion(slot);
}
void BringAlong(int player);
void InputOther(int player, uint16_t p) {
    int& mine = g_journey.party[size_t(player)];
    if (p & kB && mine >= 0) { ComeAlong(player, -1); g.sound = 3; return; }
    if (!(p & (kA | kStart))) return;
    WaitFor("Asking for a place...", AskPlaces(int(Companions().size()) + (mine < 0 ? 2 : 1)), [player](const Result& r) {
        if (r.state != Result::Done) Say(r.error); else BringAlong(player);
    });
}
void BringAlong(int player) {
    int& mine = g_journey.party[size_t(player)];
    const std::vector<Character> free = Free();
    const std::vector<uint8_t>& data = g_journey.who.data;
    if (mine < 0 && data.size() == kRecord * kRecords + 16) {                 // as last time
        const int last = int(Number(data, kRecord * kRecords + size_t(player) * 4, 4));
        if (std::any_of(free.begin(), free.end(), [&](const Character& c) { return c.slot == last; })) { ComeAlong(player, last); return; }
    }
    g.player = player;
    if (free.empty()) MakeCompanion(-1);
    else { Go(Page::Companion); g.cursor = free.front().slot; }
}

void InputDialog(uint16_t p) {
    Dialog& d = g.dialog;
    if (d.question) Step(d.choice, 2, p, kLeft | kUp, kRight | kDown);
    if (!(p & (kA | kB | kStart))) return;
    const bool yes = d.question && d.choice == 0 && !(p & kB);
    d.open = false;
    g.sound = yes || !d.question ? 2 : 3;
    if (const auto act = yes ? d.yes : d.no) act();
}

void FinishField() {
    Field& f = g.field;
    if (Trim(f.text).empty() && !f.mayBeEmpty) { g.sound = 4; return; }
    const auto done = f.done;
    const std::string text = f.text;
    CloseField();
    g.sound = 2;
    done(text);
}
void Insert(char c) { if (g.field.text.size() < g.field.limit) { g.field.text += c; g.sound = 1; } else g.sound = 4; }
void Erase() { if (!g.field.text.empty()) { g.field.text.pop_back(); g.sound = 3; } }

void InputField(uint16_t p) {
    Field& f = g.field;
    std::vector<std::pair<int, uint32_t>> keys;
    { std::lock_guard lock(g_keyLock); keys.swap(g_keys); }
    for (const auto& [code, character] : keys) {
        if (!f.open) return;
        if (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER) { FinishField(); return; }
        if (code == SDL_SCANCODE_ESCAPE) { CloseField(); g.sound = 3; return; }
        if (code == SDL_SCANCODE_BACKSPACE) Erase();
        else if (character >= 32 && character < 127) Insert(char(character));
    }
    const bool bottom = f.row == kLetterRows;
    if (Step(f.row, kLetterRows + 1, p, kUp, kDown)) {
        if (f.row == kLetterRows) f.column = std::min(2, f.column * 3 / kLetterColumns);
        else if (bottom) f.column = f.column * 5 + 1;
    }
    Step(f.column, f.row == kLetterRows ? 3 : kLetterColumns, p, kLeft, kRight);
    if (p & kStart) { FinishField(); return; }
    if (p & kB) { if (f.text.empty()) { CloseField(); g.sound = 3; } else Erase(); return; }
    if (!(p & kA)) return;
    if (f.row < kLetterRows) Insert(kLetters[f.row][f.column]);
    else if (f.column == 0) Insert(' ');
    else if (f.column == 1) Erase();
    else FinishField();
}

// ---- drawing
constexpr float kPanelX = 44, kPanelY = 68, kPanelW = 552, kPanelH = 312, kRowH = 46, kFirstRow = 102;
constexpr float kUpper = 11, kLower = 31, kOnly = 21;       // the middles of a row's two lines, or of its one

float RowY(int i) { return kFirstRow + float(i - g.top) * kRowH; }
void Mark(Painter& p, float y, float x = 84, float w = 472) { p.Glow(x - 20, y - 6, w + 40, kRowH + 8); p.Hand(x - 34, y + kOnly); }
void Arrows(Painter& p, int count) {
    if (g.top > 0) p.Line(552, kFirstRow - 10, "more above", kGrey, 0.6f, 1);
    if (g.top + kRows < count) p.Line(552, kFirstRow + kRows * kRowH + 4, "more below", kGrey, 0.6f, 1);
}

void DrawMode(Painter& p) {
    p.Title("Multiplayer");
    p.Image(kArtParty, 256, 78, 128, 104, 0, 0, 1, 1, 0.9f);
    p.Plaque(320, 224, 290, g.cursor == 0, "Local");
    p.Plaque(320, 310, 290, g.cursor == 1, "Online");
    p.Hand(136, g.cursor ? 318.0f : 232.0f);
    p.Help(g.cursor ? "Travel with friends on other PCs." : "Play together on this PC.");
}

void DrawServers(Painter& p) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title("Choose a Server");
    const int count = int(g.servers.size());
    if (!count) p.Line(320, 206, "There are no servers in servers.txt.", kCream, 0.85f, 0.5f);
    for (int i = g.top; i < std::min(count, g.top + kRows); ++i) {
        const float y = RowY(i);
        if (i == g.cursor) Mark(p, y);
        const SavedServer& s = g.servers[size_t(i)];
        const ServerStatus st = StatusOf(s.address);
        const std::string name = !st.name.empty() ? st.name : !s.name.empty() ? s.name : "Your own server";     // never the address
        const bool online = st.state == ServerStatus::Online;
        p.Line(92, y + kOnly, name.substr(0, 24), i == g.cursor ? kGold : online ? kCream : kGrey);
        std::string word = "Offline", more = "No answer right now";
        switch (st.state) {
        case ServerStatus::Online: word = "Online"; more = std::to_string(st.players) + "/" + std::to_string(st.max) + " players"; break;
        case ServerStatus::Checking: word = "Looking..."; more = ""; break;
        case ServerStatus::OutdatedClient: word = "Outdated client"; more = "Your game is too old for v" + st.version; break;
        case ServerStatus::OutdatedServer: word = "Outdated server"; more = st.version.empty() ? "Older than v0.3.0" : "Still has v" + st.version; break;
        case ServerStatus::Offline: break;
        }
        if (online) p.Image(kArtCrystal, 312, y + kOnly - 17, 32, 48, 0, 0, 0.7f, 0.7f);
        p.Line(344, y + kUpper, word, online ? kGold : kGrey, 0.9f);
        p.Line(344, y + kLower, more, online ? kCream : kGrey, 0.75f);
        if (online) {
            p.Line(552, y + kUpper, std::to_string(st.delayMs) + " ms", kCream, 0.8f, 1);
            p.Line(552, y + kLower, Count(st.caravans, "caravan", "caravans"), kCream, 0.75f, 1);
        }
    }
    Arrows(p, count);
    p.Line(92, kFirstRow + kRows * kRowH + 4, std::string("Your game: v") + kVersion + ", for servers v" + kServerVersion, kCream, 0.7f);
    p.Help(g.cursor < count && !g.servers[size_t(g.cursor)].bundled ? "A: Travel there   START: Remove   B: Back" : "A: Travel there   B: Back");
}

void DrawCaravans(Painter& p, const View& v) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(g.page == Page::OpenCaravans ? "Join a Caravan" : "Your Caravans");
    const bool open = g.page == Page::OpenCaravans;
    const int count = int(open ? v.caravans.size() : g.own.size()), rows = open ? count : count + 2;
    g.cursor = std::clamp(g.cursor, 0, std::max(0, rows - 1));
    g.top = std::min(g.top, g.cursor);
    if (open && !count) {
        p.Line(320, 206, "Nobody is playing on this server right now.", kCream, 0.85f, 0.5f);
        p.Line(320, 236, "Caravans appear here while somebody is with them.", kGrey, 0.7f, 0.5f);
    }
    for (int i = g.top; i < std::min(rows, g.top + kRows); ++i) {
        const float y = RowY(i);
        if (i == g.cursor) Mark(p, y);
        if (i >= count) {
            p.Line(92, y + kOnly, i == count ? "Join a caravan" : "Create a caravan", i == g.cursor ? kGold : kCream);
            if (i == count && !v.caravans.empty()) p.Line(416, y + kOnly, Count(int(v.caravans.size()), "caravan is open", "caravans are open"), kGold, 0.7f);
            continue;
        }
        Caravan c = open ? v.caravans[size_t(i)] : g.own[size_t(i)];
        const auto same = [&c](const Caravan& o) { return o.door == c.door; };
        const bool mine = !open || std::any_of(g.own.begin(), g.own.end(), same);
        if (!open) if (const auto it = std::find_if(v.caravans.begin(), v.caravans.end(), same); it != v.caravans.end()) { c.online = it->online; c.out = it->out; c.players = it->players; c.limit = it->limit; }
        if (!c.online && !open) c.players = std::max(0, c.players);
        for (int k = 0; k < 2; ++k) p.Crest(c.crest, 88, y, 42);
        p.Line(140, y + kUpper, c.name, i == g.cursor ? kGold : kCream, 0.95f);
        p.Line(140, y + kLower, c.unsaved ? "No saved progress yet" : c.members ? "Year " + std::to_string(c.year) + ", " + Count(c.members, "member", "members") + ", " + (open ? mine ? "joined" : c.locked ? "password" : "open to all" : Ago(c.played)) : "Has not set out yet", kCream, 0.7f, 0, 0.85f);
        if (c.players >= 0) p.Line(416, y + kUpper, Places(c) + (Full(c) ? ", full" : ""), Full(c) ? kGrey : c.players ? kGold : kCream, 0.8f);
        p.Line(416, y + kLower, !c.out.empty() ? c.out + " is travelling" : c.online && c.players < 0 ? std::to_string(c.online) + " in camp" : c.online ? "In camp" : "Nobody in camp", c.online ? kGold : kCream, 0.7f);
    }
    Arrows(p, rows);
    p.Help(open ? (count ? "A: Join this caravan   B: Back" : "B: Back") : g.cursor < count ? "A: Continue   START: Delete   B: Back"
           : g.cursor == count ? "A: See who is playing   B: Back" : "A: Create your own caravan   B: Back");
}

void Entry(Painter& p, int row, const std::string& label, const std::string& value, bool arrows) {
    const float y = kFirstRow + 4 + float(row) * 40;
    if (g.cursor == row) { p.Glow(66, y - 8, 380, 44); p.Hand(52, y + 14); }
    p.Line(92, y + 14, label, g.cursor == row ? kGold : kCream, 0.85f);
    p.Line(206, y + 14, (arrows && g.cursor == row ? "< " : "") + value + (arrows && g.cursor == row ? " >" : ""), value == "..." ? kGrey : kCream, 0.85f);
}

void DrawNewCaravan(Painter& p) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title("New Caravan");
    p.Crest(g.fresh.crest, 418, 128, 130);
    Entry(p, 0, "Name", g.fresh.name.empty() ? "..." : g.fresh.name, false);
    Entry(p, 1, "Crest", std::to_string(g.fresh.crest + 1), true);
    Entry(p, 2, "Password", g.newPassword.empty() ? "None" : std::string(g.newPassword.size(), '*').substr(0, 12), false);
    Entry(p, 3, "Options", SameOptions(g.fresh, Caravan()) ? "Standard" : "Your own", false);
    p.Plaque(250, 312, 230, g.cursor == 4, "Create");
    if (g.cursor == 4) p.Hand(98, 318);
    const char* const help[] = {"The name everyone sees, and the name of your village.", "LEFT, RIGHT: Choose the crest.",
                                       "New members need it once. Leave it empty to let everyone in.",
                                       "A: Players, prizes, loot, the moogle and the chalice. You can change them later, too.",
                                       "A: Create the caravan   B: Back"};
    p.Help(help[g.cursor % 5]);
}

void DrawOptions(Painter& p) {
    const bool may = MayChange();
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(ForNew() ? "Options" : Look().caravan.name);
    for (int i = 0; i < kOptions; ++i) {
        const float y = kFirstRow + float(i) * 35;
        const bool here = g.cursor == i;
        if (here) { p.Glow(66, y - 6, 500, 40); p.Hand(52, y + 14); }
        p.Line(92, y + 14, OptionName(i), here ? kGold : kCream, 0.85f);
        const std::string value = OptionValue(g.options, i);
        p.Line(300, y + 14, here && may ? "< " + value + " >" : value, may ? kCream : kGrey, 0.85f);
    }
    p.Line(320, 332, OptionHelp(g.options, g.cursor), kCream, 0.7f, 0.5f);
    p.Help(ForNew() || may ? "LEFT, RIGHT: Change   B: Done" : "Only the caravan's host can change these.   B: Back");
}

// The game draws the places themselves, online_slots.cpp.
std::string About(const Character& c) { return kTribes[c.tribe] + std::string(", ") + TradeName(c.trade) + "'s family"; }
void DrawCharacters(Painter& p) {
    const int count = int(g.characters.size()), pages = Pages(g.characters.size());
    const std::string more = pages > 1 ? "   L, R: Page " + std::to_string(g.cursor / kPlaces + 1) + " of " + std::to_string(pages) : "";
    p.Help(g.cursor < count ? About(g.characters[size_t(g.cursor)]) + "   A: Travel   START: Farewell" + more : "A: Create a character   B: Back" + more);
}
void DrawCompanion(Painter& p) {
    const std::vector<Character> all = Roster();
    const auto c = std::find_if(all.begin(), all.end(), [](const Character& o) { return o.slot == g.cursor; });
    const std::string who = "Player " + std::to_string(g.player + 1) + "   ";
    if (c != all.end()) p.Help(who + About(*c) + (Taken(c->slot) ? "   Plays already" : "   A: Travel   B: Back"));
    else p.Help(who + "A: Create a character   B: Back");
}

void DrawCamp(Painter& p, const View& v) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(v.caravan.name);
    for (int i = 0; i < 2; ++i) p.Crest(v.caravan.crest, 92, 94, 48);
    p.Line(156, 108, "Year " + std::to_string(v.caravan.year) + (v.caravan.prizes == kShared ? ", shared prizes" : "") + (v.caravan.players >= 0 ? ", " + Places(v.caravan) : ""), kGold, 0.85f);
    // Everybody has a row, those who share a PC below each other.
    struct Row { const Member* who; const Member* of; int hidden; };
    std::vector<Row> rows;
    std::vector<Member> own;
    int out = 0;
    for (const Character& c : Companions()) own.push_back({c.name, c.tribe, c.gender, c.look, c.trade});
    bool found = false;
    for (const Member& m : v.members) {
        const bool mine = !found && Mine(m);
        found = found || mine;
        const std::vector<Member>& more = mine ? own : m.mates;
        const size_t shown = !m.online ? 0 : mine ? more.size() : std::min(more.size(), size_t(m.players - 1));
        if (m.out && !mine) out += m.players;
        rows.push_back({&m, &m, m.online && !mine ? m.players - 1 - int(shown) : 0});
        for (size_t i = 0; i < shown; ++i) rows.push_back({&more[i], &m, 0});
        if (m.online && !mine && m.ready > 0) rows.push_back({nullptr, &m, 0});
    }
    p.Line(156, 129, v.caravan.choosing > 0 ? (v.caravan.choosing > 1 ? std::to_string(v.caravan.choosing) + " friends are" : std::string("A friend is")) + " choosing a character." : v.caravan.out.empty() ? "The caravan is in camp." : out > 1 ? v.caravan.out + " and " + std::to_string(out - 1) + " more are travelling." : v.caravan.out + " is travelling.", kCream, 0.7f);
    const size_t down = rows.size() > 8 ? 6 : 4;            // rows in each of the two columns
    const float step = 132 / float(down), face = down > 4 ? step + 3 : step, size = down > 4 ? 0.7f : 0.85f;
    for (size_t i = 0; i < std::min(rows.size(), down * 2); ++i) {
        const Member& m = *rows[i].of;
        const float x = i >= down ? 330.0f : 90.0f, y = 146 + float(i % down) * step, middle = y + face / 2;
        if (!rows[i].who) {                                  // still at the creation screen
            p.Line(x + 44, middle, "Player " + std::to_string(m.ready + 1), kGrey, size);
            p.Line(x + 140, middle, "getting ready", kGold, 0.6f);
            continue;
        }
        const Member& who = *rows[i].who;
        p.Face(who.tribe, who.gender, who.look, x, y, face, m.online ? 1.0f : 0.4f);
        if (&who == &m && (v.caravan.head.empty() ? m.out && m.name == v.caravan.out : m.head)) p.Crown(x + 124, middle - 4, 13);
        p.Line(x + 44, middle, who.name, m.online ? kCream : kGrey, size);
        p.Line(x + 140, middle, (m.out ? "travelling" : m.online ? "in camp" : "away") + (rows[i].hidden > 0 ? " (+" + std::to_string(rows[i].hidden) + ")" : std::string()), m.online ? kGold : kGrey, 0.6f);
    }
    if (rows.size() > down * 2) p.Line(552, 108, "and " + std::to_string(rows.size() - down * 2) + " more", kGrey, 0.65f, 1);
    const std::vector<Character> all = Roster();
    for (int i = 0; i < 4; ++i) {                      // who plays on this PC
        const float x = 92 + float(i) * 117;
        const auto c = std::find_if(all.begin(), all.end(), [&](const Character& o) { return o.slot == g_journey.party[size_t(i)]; });
        p.Shade(x - 5, 286, 113, 26, 0.3f);
        p.Line(x, 299, std::to_string(i + 1), kGold, 0.7f);
        if (c != all.end()) { p.Face(c->tribe, c->gender, c->look, x + 14, 286, 25); p.Line(x + 44, 299, c->name, kCream, 0.7f); }
        else p.Line(x + 18, 299, Full(v.caravan) ? "Full" : "A: Join", kGrey, 0.62f);
    }
    const Ways ways = CampWays(v);
    if (ways.join && ways.setOut) {
        p.Plaque(320, 332, 240, g.cursor == 0, "Join Your Friends");
        p.Plaque(320, 366, 240, g.cursor != 0, "Set Out");
        p.Hand(164, g.cursor ? 372.0f : 338.0f);
        p.Help(std::string(g.cursor ? "Begin on the world map." : "Go straight to where your friends are.") + "   Y: Options");
        return;
    }
    const bool soon = g.going || WithHost(v) != Along::No;
    if (soon || (!ways.join && !ways.setOut)) {
        if (soon) p.Line(320, 352, v.caravan.out + " sets out, and you go along...", kGold, 0.8f, 0.5f);
        else if (!v.caravan.head.empty()) p.Line(320, 352, "You set out together with " + v.caravan.head + ", the host.", kGold, 0.8f, 0.5f);
        p.Help("Y: Options   B: Leave the camp");
        return;
    }
    p.Plaque(320, 344, ways.join ? 240 : 200, true, ways.join ? "Join Your Friends" : "Set Out");
    p.Hand(ways.join ? 164.0f : 184.0f, 349);
    p.Help(ways.join ? "A: Go to your friends   Y: Options   B: Leave the camp" : "A: Set out   Y: Options   B: Leave the camp");
}

void DrawDialog(Painter& p) {
    const Dialog& d = g.dialog;
    const std::vector<std::string> lines = p.Wrap(d.text, 380, 0.85f);
    const float h = std::max(120.0f, 64 + float(lines.size()) * 26 + (d.question ? 40.0f : 0)), y = 216 - h / 2;
    p.Shade(0, 0, 640, 448, 0.45f);
    p.Window(96, y, 448, h);
    const float first = y + (h - (d.question ? 36 : 0)) / 2 - float(lines.size() - 1) * 13;       // in the middle of what is free
    for (size_t i = 0; i < lines.size(); ++i) p.Line(320, first + float(i) * 26, lines[i], kCream, 0.85f, 0.5f);
    if (d.question) {
        const float by = y + h - 40;
        p.Line(240, by, "Yes", d.choice == 0 ? kGold : kGrey, 1, 0.5f);
        p.Line(400, by, "No", d.choice == 1 ? kGold : kGrey, 1, 0.5f);
        p.Hand(d.choice ? 346 : 180, by);
    }
    p.Help(d.question ? "A: Decide   B: No" : "A: Continue");
}

void DrawField(Painter& p) {
    const Field& f = g.field;
    p.Shade(0, 0, 640, 448, 0.45f);
    p.Window(64, 58, 512, 320);
    p.Line(320, 89, f.title, kGold, 0.9f, 0.5f);
    std::string shown = f.secret && !f.text.empty() ? std::string(f.text.size() - 1, '*') + f.text.back() : f.text;
    if (shown.size() > 30) shown = shown.substr(shown.size() - 30);
    p.Shade(100, 106, 440, 34, 0.35f);
    const bool blink = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() / 400 % 2 == 0;
    p.Line(112, 123, shown, kCream, 0.95f);
    if (blink) p.Line(112 + p.Width(shown, 0.95f) + 1, 123, "_", kGold, 0.95f);
    p.Line(540, 150, std::to_string(f.text.size()) + "/" + std::to_string(f.limit), kGrey, 0.6f, 1);
    for (int r = 0; r < kLetterRows; ++r)
        for (int c = 0; c < kLetterColumns; ++c) {
            const bool here = f.row == r && f.column == c;
            const float x = 116 + float(c) * 34, y = 162 + float(r) * 27;
            if (here) p.Glow(x - 22, y - 5, 44, 36);
            p.Line(x, y + 13, std::string(1, kLetters[r][c]), here ? kGold : kCream, 0.85f, 0.5f);
        }
    static const char* const bottom[] = {"Space", "Erase", "Done"};
    for (int c = 0; c < 3; ++c) {
        const bool here = f.row == kLetterRows && f.column == c;
        const float x = 176 + float(c) * 144;
        if (here) { p.Glow(x - 56, 322, 112, 38); p.Hand(x - 72, 341); }
        p.Line(x, 341, bottom[c], here ? kGold : kCream, 0.9f, 0.5f);
    }
    p.Help("Type on your keyboard, or A: Choose   B: Erase   START: Done");
}

void DrawOver(Painter& p) {
    if (g.field.open) DrawField(p);
    if (g.dialog.open) DrawDialog(p);
    if (!g.busy.empty() && WaitedFor(300)) {          // not for an answer that comes at once
        p.Shade(0, 0, 640, 448, 0.35f);
        p.Window(150, 172, 340, 96);
        const int frame = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() / 90 % 8);
        p.Image(kArtCrystal, 172, 196, 32, 48, float(frame * 32), 0);
        p.Line(212, 220, g.busy, kCream, 0.8f);
    }
}

} // namespace

// ---------------------------------------------------------------- the hooks' side
void OpenMenu() { g = State(); g.page = Page::Mode; g.cursor = 1; g.sound = 2; }
static void FollowLink(const JoinLink& link) {
    if (g.field.open) CloseField();
    Disconnect();
    g = State();
    g.page = Page::Mode; g.cursor = 1;
    Go(Page::Servers);
    EnterServers();
    const auto full = [](std::string a) { for (char& c : a) c = char(std::tolower(static_cast<unsigned char>(c))); return a.find(':') == std::string::npos ? a + ":" + std::to_string(kDefaultPort) : a; };
    const auto same = [&](const SavedServer& s) { return full(s.address) == full(link.server); };
    const auto at = std::find_if(g.servers.begin(), g.servers.end(), same);
    // A link may come from anywhere: it only leads to servers this player has chosen.
    if (at == g.servers.end()) { Say("This caravan is on a server that is not in your list: " + link.server + ". If you trust it, add it to servers.txt in the game's folder and use the link again."); return; }
    g.cursor = int(at - g.servers.begin());
    EnterCaravans(*at, [link] {
        Go(Page::OpenCaravans);
        const View v = Look();
        const auto c = std::find_if(v.caravans.begin(), v.caravans.end(), [&](const Caravan& o) { return o.door == link.door; });
        if (c == v.caravans.end()) { Say("Nobody is with that caravan any more."); return; }
        g.cursor = int(c - v.caravans.begin());
        EnterCharacters(*c, link.password);
    });
}
void OpenByLink(const JoinLink& link) {
    if (MenuOpen() && Look().joined) {
        const Caravan now = Look().caravan;
        if (now.door == link.door) { Say("You are with this caravan already."); return; }
        Ask("Leave " + now.name + " and join the caravan from the web page?", [link] { FollowLink(link); });
        return;
    }
    FollowLink(link);
}
void CreateLocal(int player, int slot, std::function<void(const Character*)> done) {
    g = State();
    g.page = Page::NewCharacter;
    g.player = player; g.slot = slot; g.made = std::move(done);
}
bool CreatingLocal() { return g.made && g.back.empty(); }
int MenuPlayer() { return g.page == Page::Companion || (g.made && !g.back.empty()) ? g.player : 0; }
void MenuOther(int player, uint16_t pressed) { if (g.page == Page::Camp && !g.dialog.open && !g.field.open && !g.pending && g.choice == Choice::None) InputOther(player, pressed); }
bool InRecord(const std::vector<uint8_t>& data, int slot) {
    if (data.size() != kRecord * kRecords + 16 || slot < 0 || slot >= int(kRecords)) return false;
    return Number(data, size_t(slot) * kRecord + 0x5B4, 4) != 0;
}
void StopCreating() { if (g.made) { CloseField(); g = State(); } }
void CloseMenu() { if (g.field.open) CloseField(); g = State(); }
bool MenuOpen() { return g.page != Page::Closed; }
bool Typing() { return g_typing; }
MakeOrder MakeWanted() {
    MakeOrder o;
    if (g.page != Page::NewCharacter || g.dialog.open || g.pending) return o;
    o.wanted = true;
    if (CreatingLocal()) { o.map = true; o.slot = g.slot; o.player = g.player; }
    else if (g.made) { o.slot = NewSlot(); o.player = g.player; o.others = Roster(); }
    return o;
}
// What the page shows, for a player outside the game (online_bot.h).
std::string BotMenu() {
    Json j;
    j.Set("page", int64_t(g.page));
    if (g.page == Page::Closed) return j.Dump();
    const View v = Look();
    int count = 0;
    Json rows = Json::List();
    switch (g.page) {
    case Page::Mode: count = 2; break;
    case Page::Servers: count = int(g.servers.size()); for (const SavedServer& s : g.servers) rows.Add(s.address + (StatusOf(s.address).state == ServerStatus::Online ? " online" : "")); break;
    case Page::Caravans: count = int(g.own.size()); for (const Caravan& c : g.own) rows.Add(c.name); break;
    case Page::OpenCaravans: count = int(v.caravans.size()); for (const Caravan& c : v.caravans) rows.Add(c.name); break;
    case Page::Characters: count = int(g.characters.size()); for (const Character& c : g.characters) rows.Add(c.name); break;
    case Page::Options: count = kOptions; for (int i = 0; i < kOptions; ++i) rows.Add(OptionValue(g.options, i)); break;
    case Page::Camp: for (const Member& m : v.members) if (m.online) { rows.Add(m.name); ++count; } break;
    default: break;
    }
    Ways ways = g.page == Page::Camp ? CampWays(v) : Ways();
    if (WithHost(v) != Along::No) ways = Ways();             // nothing to press
    j.Set("cursor", int64_t(g.cursor)).Set("count", int64_t(count)).Set("rows", std::move(rows)).Set("busy", bool(g.pending)).Set("join", ways.join).Set("setout", ways.setOut);
    j.Set("may", g.page == Page::Options && MayChange());
    if (g.dialog.open) j.Set("dialog", g.dialog.text).Set("question", g.dialog.question).Set("choice", int64_t(g.dialog.choice));
    if (g.field.open) j.Set("field", g.field.title).Set("text", g.field.text).Set("row", int64_t(g.field.row)).Set("column", int64_t(g.field.column));
    return j.Dump();
}
uint16_t TakeMakeButtons() { return std::exchange(g.making, uint16_t(0)); }
void MakeDone(const Character* c) {
    if (g.made) FinishLocal(c);
    else if (!c) Back();
    else { g.draft = *c; g.draft.slot = 0; SaveDraft(); }
}
void TypeName(bool on) { if (!g.field.open) g_typing = on; }
std::vector<std::pair<int, uint32_t>> TakeKeys() { std::lock_guard lock(g_keyLock); return std::exchange(g_keys, {}); }
Choice TakeChoice() { return std::exchange(g.choice, Choice::None); }
Journey& CurrentJourney() { return g_journey; }

void TypeKey(int scancode, uint32_t character) {
    std::lock_guard lock(g_keyLock);
    if (g_keys.size() < 64) g_keys.emplace_back(scancode, character);
}

void MenuInput(uint16_t pressed) {
    if (!MenuOpen()) return;
    if (MenuPlayer() != g.gettingReady) TellCamp();
    if (g.pending) {
        const Result r = Poll(g.pending);
        if (r.state == Result::Waiting) return;
        g.pending.reset();
        g.busy.clear();
        const auto then = std::move(g.then);
        g.then = nullptr;
        then(r);
        return;
    }
    const auto now = Clock::now();
    if (g.page == Page::Servers && g.listNumber != ServerListNumber() && !g.dialog.open && !g.field.open) {      // today's list has come: stay on the same row
        const std::string address = g.cursor < int(g.servers.size()) ? g.servers[size_t(g.cursor)].address : "";
        EnterServers();
        const auto at = std::find_if(g.servers.begin(), g.servers.end(), [&](const SavedServer& s) { return s.address == address; });
        g.cursor = at == g.servers.end() ? 0 : int(at - g.servers.begin());
    }
    if (g.page == Page::Servers && now > g.nextCheck) {
        for (const SavedServer& s : g.servers) CheckServer(s.address);
        g.nextCheck = now + std::chrono::seconds(5);
    }
    if (g.page >= Page::Caravans && !g.dialog.open && !CreatingLocal()) {
        const View v = Look();
        if (!v.connected || ((g.page == Page::Camp || g.page == Page::Companion || g.made || (g.page == Page::Options && !ForNew())) && !v.joined)) {
            const std::string why = v.trouble.empty() ? "The connection to the server was lost." : v.trouble;
            if (g.field.open) CloseField();
            g.made = nullptr;
            Disconnect();
            while (g.page != Page::Servers && g.page != Page::Closed) Back();
            EnterServers();
            Say(why);
            return;
        }
        if ((g.page == Page::Caravans || g.page == Page::OpenCaravans) && now > g.nextList && !g.field.open) { RefreshCaravans(); g.nextList = now + std::chrono::seconds(4); }
    }
    if (g.field.open) { InputField(pressed); return; }
    if (g.dialog.open) { InputDialog(pressed); return; }
    if (g.page == Page::Options && !ForNew() && WithHost(Look()) == Along::Now) Back();
    switch (g.page) {
    case Page::Closed: break;
    case Page::Mode: InputMode(pressed); break;
    case Page::Servers: InputServers(pressed); break;
    case Page::Caravans: InputCaravans(pressed); break;
    case Page::OpenCaravans: InputOpenCaravans(pressed); break;
    case Page::NewCaravan: InputNewCaravan(pressed); break;
    case Page::Characters: InputCharacters(pressed); break;
    case Page::NewCharacter: InputNewCharacter(pressed); break;
    case Page::Camp: InputCamp(pressed); break;
    case Page::Companion: InputCompanion(pressed); break;
    case Page::Options: InputOptions(pressed); break;
    }
}

void DrawMenu(CpuContext* ctx) {
    if (g.sound && !FfccSmooth::Drawing()) PlaySound(ctx, std::exchange(g.sound, 0));
    if (!MenuOpen() || SlotsWanted().wanted) return;
    Painter p(ctx);
    if (Quiet()) { p.Help(" "); return; }             // the title's own words are below
    const View v = g.page >= Page::Caravans ? Look() : View();
    switch (g.page) {
    case Page::Closed: break;
    case Page::Mode: DrawMode(p); break;
    case Page::Servers: DrawServers(p); break;
    case Page::Caravans:
    case Page::OpenCaravans: DrawCaravans(p, v); break;
    case Page::NewCaravan: DrawNewCaravan(p); break;
    case Page::Options: DrawOptions(p); break;
    case Page::Characters:
    case Page::Companion:
    case Page::NewCharacter: break;
    case Page::Camp: DrawCamp(p, v); break;
    }
    DrawOver(p);
}

SlotsOrder SlotsWanted() {
    SlotsOrder o;
    if ((g.page != Page::Characters && g.page != Page::Companion) || Quiet()) return o;
    o.wanted = true;
    if (g.page == Page::Characters) {
        const size_t first = size_t(g.cursor / kPlaces * kPlaces);
        for (size_t i = 0; i < size_t(kPlaces) && first + i < g.characters.size(); ++i) o.who[i] = g.characters[first + i];
        o.at[0] = g.cursor % kPlaces;
        return o;
    }
    for (const Character& c : Roster()) if (c.slot >= 0 && c.slot < kPlaces) o.who[size_t(c.slot)] = c;
    o.at = g_journey.party;
    o.player = g.player;
    o.at[size_t(g.player)] = g.cursor;
    return o;
}
void DrawOverSlots(CpuContext* ctx) {
    Painter p(ctx);
    if (g.page == Page::Characters) DrawCharacters(p); else DrawCompanion(p);
    DrawOver(p);
}

} // namespace FfccOnline
#endif
