// The online menus: Local / Online -> servers -> caravans -> characters -> the caravan's camp.
#include "online_menu.h"
#include "online_draw.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <atomic>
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

enum class Page { Closed, Mode, Servers, Caravans, NewCaravan, Characters, NewCharacter, Camp };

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

    std::string newName, newPassword;
    int newCrest = 0;

    std::vector<Character> characters;
    Character draft;
    Caravan caravan;
    std::string password;

    std::string busy;
    Pending pending;
    std::function<void(const Result&)> then;

    Field field;
    Dialog dialog;
    int sound = 0;
    Choice choice = Choice::None;

    int player = 0;                                    // local roster: who is making a character, among whom
    std::vector<Character> others;
    std::function<void(const Character*)> made;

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
void WaitFor(const std::string& text, Pending p, std::function<void(const Result&)> then) { g.busy = text; g.pending = std::move(p); g.then = std::move(then); }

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

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(' ') - a + 1);
}
std::string Count(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
std::string Ago(int64_t when) {
    const int64_t days = (int64_t(std::time(nullptr)) - when) / 86400;
    return days <= 0 ? "played today" : days == 1 ? "played yesterday" : "played " + std::to_string(days) + " days ago";
}

// ---- steps between the pages
bool Bundled(const std::string& address) {
    for (const SavedServer& s : BundledServers()) if (s.address == address) return true;
    return false;
}
void EnterServers() {           // the ones that come with the game first, then the player's own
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
void EnterCaravans(const SavedServer& s) {
    g.server = s;
    WaitFor("Travelling to the server...", Connect(s.address), [](const Result& r) {
        if (r.state != Result::Done) { Say(r.error); return; }
        const ServerStatus status = StatusOf(g.server.address);
        if (!status.name.empty()) g.server.name = status.name;
        RememberServer(g.server.address, g.server.name);
        g.nextList = Clock::now() + std::chrono::seconds(4);
        Go(Page::Caravans);
        g.back.back().second = 0;
    });
}
void EnterCharacters(const Caravan& c) {
    g.caravan = c;
    g.characters = LoadCharacters();
    Go(Page::Characters);
}
void Join(const Character& who, const std::string& password) {
    WaitFor("Joining the caravan...", JoinCaravan(g.caravan.id, who, password), [who](const Result& r) {
        if (r.state == Result::NeedPassword) {
            OpenField("Password of " + g.caravan.name, "", 24, true, false, [who](const std::string& p) { Join(who, p); });
        } else if (r.state != Result::Done) {
            g.password.clear();
            Say(r.error);
        } else {
            g_journey.who = who;
            SaveCharacter(who);                        // the last used one comes first
            Go(Page::Camp);
            g.sound = 11;
        }
    });
}
void Leave() { LeaveCaravan(); g.password.clear(); while (g.page != Page::Caravans && g.page != Page::Closed) Back(); g.cursor = 0; }

// ---- input per page
void InputMode(uint16_t p) {
    Step(g.cursor, 2, p, kUp | kLeft, kDown | kRight);
    if (p & kB) { Back(); return; }
    if (!(p & (kA | kStart))) return;
    if (g.cursor == 1) { Go(Page::Servers); EnterServers(); }
    else { g.choice = Choice::Local; g.page = Page::Closed; }
}

void AddServer(const std::string& text) {          // text: the address it replaces, if any
    OpenField("Server address", text, 48, false, false, [text](const std::string& typed) {
        std::string address;
        for (const char c : typed) if (c != ' ') address += c;
        std::vector<SavedServer> list = LoadServers();
        const auto old = std::find_if(list.begin(), list.end(), [&](const SavedServer& s) { return s.address == text; });
        const size_t at = size_t(old - list.begin());
        if (old != list.end()) list.erase(old);
        std::erase_if(list, [&](const SavedServer& s) { return s.address == address; });
        if (!address.empty() && !Bundled(address)) list.insert(list.begin() + std::ptrdiff_t(std::min(at, list.size())), {"", address});
        SaveServers(list);
        EnterServers();
        for (size_t i = 0; i < g.servers.size(); ++i) if (g.servers[i].address == address) g.cursor = int(i);
    });
}
void InputServers(uint16_t p) {
    const int count = int(g.servers.size());
    MoveInList(count + 1, p);
    if (p & kB) { Back(); return; }
    const bool onServer = g.cursor < count;
    if (p & kStart && onServer) {
        if (g.servers[size_t(g.cursor)].bundled) { Say("This server comes with the game. It is listed in servers.txt."); return; }
        Ask("Remove this server from the list?\nCaravans on it are not touched.", [address = g.servers[size_t(g.cursor)].address] {
            std::vector<SavedServer> list = LoadServers();
            std::erase_if(list, [&](const SavedServer& s) { return s.address == address; });
            SaveServers(list);
            EnterServers();
            g.cursor = std::min(g.cursor, int(g.servers.size()));
        });
    } else if (p & kA) {
        if (!onServer) { AddServer(""); return; }
        const ServerStatus s = StatusOf(g.servers[g.cursor].address);
        if (s.state == ServerStatus::Different) Say("This server speaks another version. The game or the server needs an update.");
        else if (s.state == ServerStatus::Offline) {
            const SavedServer& own = g.servers[size_t(g.cursor)];
            if (own.bundled) { Say("This server does not answer right now. Please try again later."); return; }
            Ask("This server does not answer.\nChange its address?", [address = own.address] { AddServer(address); });
        } else EnterCaravans(g.servers[g.cursor]);
    }
}

void InputCaravans(uint16_t p) {
    const View v = Look();
    MoveInList(int(v.caravans.size()) + 1, p);
    if (p & kB) { Disconnect(); Back(); EnterServers(); return; }
    if (!(p & kA)) return;
    g.password.clear();
    if (g.cursor < int(v.caravans.size())) EnterCharacters(v.caravans[size_t(g.cursor)]);
    else { g.newName.clear(); g.newPassword.clear(); g.newCrest = 0; Go(Page::NewCaravan); }
}

void InputNewCaravan(uint16_t p) {
    Step(g.cursor, 4, p, kUp, kDown);
    if (p & kB) { Back(); return; }
    if (g.cursor == 1 && Step(g.newCrest, 4, p, kLeft, kRight)) return;
    if (!(p & kA)) return;
    if (g.cursor == 0) OpenField("Caravan name", g.newName, 14, false, false, [](const std::string& t) { g.newName = Trim(t); g.cursor = 1; });
    else if (g.cursor == 1) { g.newCrest = (g.newCrest + 1) % 4; g.sound = 1; }
    else if (g.cursor == 2) OpenField("Password (empty: everyone may join)", g.newPassword, 24, true, true, [](const std::string& t) { g.newPassword = t; g.cursor = 3; });
    else if (g.newName.empty()) Say("Give your caravan a name first.");
    else WaitFor("Creating the caravan...", CreateCaravan(g.newName, g.newCrest, g.newPassword), [](const Result& r) {
        if (r.state != Result::Done) { Say(r.error); return; }
        Caravan c;
        c.id = r.id; c.name = g.newName; c.crest = g.newCrest; c.locked = !g.newPassword.empty();
        g.password = g.newPassword;
        Back();
        g.nextList = Clock::now();
        EnterCharacters(c);
    });
}

void InputCharacters(uint16_t p) {
    const int count = int(g.characters.size());
    MoveInList(count + 1, p);
    if (p & kB) { Back(); return; }
    if (p & kStart && g.cursor < count) {
        const Character c = g.characters[size_t(g.cursor)];
        Ask("Say farewell to " + c.name + "?\nThis removes the character from this PC.", [c] { DeleteCharacter(c.uid); g.characters = LoadCharacters(); });
    } else if (p & kA) {
        if (g.cursor < count) Join(g.characters[size_t(g.cursor)], g.password);
        else { g.draft = Character(); Go(Page::NewCharacter); }
    }
}

void FinishLocal(const Character* c) {
    const auto made = std::move(g.made);
    const int sound = c ? 11 : 3;
    g = State();
    g.sound = sound;
    made(c);
}

void InputNewCharacter(uint16_t p) {
    Step(g.cursor, 6, p, kUp, kDown);
    if (p & kB) { if (g.made) FinishLocal(nullptr); else Back(); return; }
    int* const values[] = {nullptr, &g.draft.tribe, &g.draft.gender, &g.draft.look, &g.draft.trade};
    const int counts[] = {0, 4, 2, 4, 8};
    if (g.cursor >= 1 && g.cursor <= 4) {
        Step(*values[g.cursor], counts[g.cursor], p, kLeft, uint16_t(kRight | kA));
        return;
    }
    if (!(p & kA)) return;
    if (g.cursor == 0) OpenField("Character name", g.draft.name, 7, false, false, [](const std::string& t) { g.draft.name = Trim(t); g.cursor = 1; });
    else if (g.draft.name.empty()) Say("Give your character a name first.");
    else if (g.made) {                                 // what the game itself asks for: nobody twice in one caravan
        for (const Character& o : g.others) {
            if (o.name == g.draft.name) { Say("Somebody in the caravan is called " + o.name + " already."); return; }
            if (o.tribe == g.draft.tribe && o.gender == g.draft.gender && o.look == g.draft.look) { Say(o.name + " looks just like that already."); return; }
            if (o.trade == g.draft.trade) { Say(o.name + "'s family does that work already."); return; }
        }
        const Character who = g.draft;
        FinishLocal(&who);
    } else {
        g.draft.uid = RandomHex(16);
        if (!SaveCharacter(g.draft)) { Say("The character could not be saved to this PC."); return; }
        g.characters = LoadCharacters();
        const Character who = g.draft;
        Back();
        g.cursor = 0;
        Join(who, g.password);
    }
}

bool CanJoin() { return !Look().caravan.where.empty(); }

void InputCamp(uint16_t p) {
    if (!CanJoin()) g.cursor = 0;
    else if (p & (kUp | kDown)) { g.cursor = g.cursor ? 0 : 1; g.sound = 1; return; }
    if (p & kB) { Ask("Leave the caravan's camp?", [] { Leave(); }); return; }
    if (p & (kLeft | kRight)) { g_journey.together = !g_journey.together; g.sound = 1; return; }
    if (!(p & (kA | kStart))) return;
    g_journey.join = CanJoin() && g.cursor == 0;
    WaitFor("Getting the caravan ready...", SetOut(), [](const Result& r) {
        if (r.state != Result::Done) { Say(r.error); return; }
        g_journey.caravan = Look().caravan;
        g_journey.progress = r.data;
        const auto go = [](bool opening) { g_journey.opening = opening; g.choice = Choice::SetOut; g.sound = 11; };
        if (!r.data.empty() || g_journey.join) { go(false); return; }
        Ask("A new caravan sets out for the first time. Watch the opening?", [go] { go(true); });
        g.dialog.no = [go] { go(false); };
        g.dialog.choice = 0;
    });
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
constexpr float kPanelX = 44, kPanelY = 68, kPanelW = 552, kPanelH = 312, kRowH = 46, kFirstRow = 100;

float RowY(int i) { return kFirstRow + float(i - g.top) * kRowH; }
void Mark(Painter& p, float y, float x = 84, float w = 472) { p.Glow(x - 20, y - 6, w + 40, kRowH + 8); p.Hand(x - 34, y + 8); }
void Arrows(Painter& p, int count) {
    if (g.top > 0) p.Centered(320, kFirstRow - 20, "^", kGold, 0.9f);
    if (g.top + kRows < count) p.Text(520, kFirstRow + kRows * kRowH - 8, "more", kGrey, 0.7f);
}

void DrawMode(Painter& p) {
    p.Title("Multiplayer");
    p.Image(kArtParty, 256, 78, 128, 104, 0, 0, 1, 1, 0.9f);
    p.Plaque(320, 224, 290, g.cursor == 0, "Local");
    p.Plaque(320, 310, 290, g.cursor == 1, "Online");
    p.Hand(136, g.cursor ? 294 : 208);
    p.Help(g.cursor ? "Travel with a caravan kept on a server." : "Play together on this PC.");
}

void DrawServers(Painter& p) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title("Choose a Server");
    const int count = int(g.servers.size());
    for (int i = g.top; i < std::min(count + 1, g.top + kRows); ++i) {
        const float y = RowY(i);
        if (i == g.cursor) Mark(p, y);
        if (i == count) { p.Text(92, y + 10, "Add a server", i == g.cursor ? kGold : kCream); continue; }
        const SavedServer& s = g.servers[size_t(i)];
        const ServerStatus st = StatusOf(s.address);
        const std::string name = !st.name.empty() ? st.name : !s.name.empty() ? s.name : s.address;
        const bool online = st.state == ServerStatus::Online;
        p.Text(92, y, name.substr(0, 24), i == g.cursor ? kGold : online ? kCream : kGrey, 0.95f);
        p.Text(92, y + 22, name == s.address ? "" : s.address.substr(0, 34), kCream, 0.7f, 0.85f);
        const std::string word = online ? "Online" : st.state == ServerStatus::Checking ? "Looking..." : st.state == ServerStatus::Different ? "Other version" : "Offline";
        if (online) p.Image(kArtCrystal, 398, y - 2, 32, 48, 0, 0, 0.7f, 0.7f);
        p.Text(428, y, word, online ? kGold : kGrey, 0.85f);
        if (online) p.Text(428, y + 22, std::to_string(st.players) + "/" + std::to_string(st.max) + " players  " + std::to_string(st.delayMs) + " ms", kCream, 0.7f);
    }
    Arrows(p, count + 1);
    p.Help(g.cursor < count ? (g.servers[size_t(g.cursor)].bundled ? "A: Travel there   B: Back" : "A: Travel there   START: Remove   B: Back") : "A: Type a server's address   B: Back");
}

void DrawCaravans(Painter& p, const View& v) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(g.server.name.empty() ? "Caravans" : g.server.name.substr(0, 20));
    const int count = int(v.caravans.size());
    g.cursor = std::min(g.cursor, count);
    g.top = std::min(g.top, g.cursor);
    for (int i = g.top; i < std::min(count + 1, g.top + kRows); ++i) {
        const float y = RowY(i);
        if (i == g.cursor) Mark(p, y);
        if (i == count) { p.Text(92, y + 10, "Create a caravan", i == g.cursor ? kGold : kCream); continue; }
        const Caravan& c = v.caravans[size_t(i)];
        for (int k = 0; k < 2; ++k) p.Crest(c.crest, 88, y - 1, 42);
        p.Text(140, y, c.name, i == g.cursor ? kGold : kCream, 0.95f);
        p.Text(140, y + 22, "Year " + std::to_string(c.year) + ", " + Count(c.members, "member", "members") + ", " + Ago(c.played), kCream, 0.7f, 0.85f);
        p.Text(416, y, c.locked ? "Password" : "Open to all", c.locked ? kGrey : kCream, 0.75f);
        p.Text(416, y + 22, !c.out.empty() ? c.out + " is travelling" : c.online ? std::to_string(c.online) + " in camp" : "Nobody in camp", c.online ? kGold : kCream, 0.7f);
    }
    Arrows(p, count + 1);
    p.Help(g.cursor < count ? "A: Join this caravan   B: Back" : "A: Create your own caravan   B: Back");
}

void Entry(Painter& p, int row, const std::string& label, const std::string& value, bool arrows) {
    const float y = kFirstRow + 4 + float(row) * 40;
    if (g.cursor == row) { p.Glow(66, y - 8, 380, 44); p.Hand(52, y); }
    p.Text(92, y, label, g.cursor == row ? kGold : kCream, 0.85f);
    p.Text(206, y, (arrows && g.cursor == row ? "< " : "") + value + (arrows && g.cursor == row ? " >" : ""), value == "..." ? kGrey : kCream, 0.85f);
}

void DrawNewCaravan(Painter& p) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title("New Caravan");
    p.Crest(g.newCrest, 418, 128, 130);
    Entry(p, 0, "Name", g.newName.empty() ? "..." : g.newName, false);
    Entry(p, 1, "Crest", std::to_string(g.newCrest + 1), true);
    Entry(p, 2, "Password", g.newPassword.empty() ? "None" : std::string(g.newPassword.size(), '*').substr(0, 12), false);
    p.Plaque(250, 312, 230, g.cursor == 3, "Create");
    if (g.cursor == 3) p.Hand(98, 298);
    static const char* const help[] = {"The name everyone sees, and the name of your village.", "LEFT, RIGHT: Choose the crest.",
                                       "Friends need it once. Leave it empty to let everyone in.", "A: Create the caravan   B: Back"};
    p.Help(help[g.cursor & 3]);
}

void DrawCharacters(Painter& p) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title("Who Will Travel?");
    const int count = int(g.characters.size());
    for (int i = g.top; i < std::min(count + 1, g.top + kRows); ++i) {
        const float y = RowY(i);
        if (i == g.cursor) Mark(p, y);
        if (i == count) { p.Text(92, y + 10, "New character", i == g.cursor ? kGold : kCream); continue; }
        const Character& c = g.characters[size_t(i)];
        p.Face(c.tribe, c.gender, c.look, 88, y - 2, 44);
        p.Text(144, y + 8, c.name, i == g.cursor ? kGold : kCream);
        p.Text(286, y + 10, kTribes[c.tribe] + std::string(", ") + TradeName(c.trade) + "'s family", kCream, 0.7f);
    }
    Arrows(p, count + 1);
    p.Help(g.cursor < count ? "A: Travel as this character   START: Farewell   B: Back" : "A: Create a character   B: Back");
}

void DrawNewCharacter(Painter& p) {
    const Character& c = g.draft;
    if (g.made) p.Shade(0, 0, 640, 448, 0.6f);
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(g.made ? "Player " + std::to_string(g.player + 1) + ": New Character" : "New Character");
    p.Crest(c.tribe, 412, 100, 140, 0.45f);
    p.Face(c.tribe, c.gender, c.look, 422, 112, 120);
    p.Centered(482, 246, c.name.empty() ? "?" : c.name, kGold);
    Entry(p, 0, "Name", c.name.empty() ? "..." : c.name, false);
    Entry(p, 1, "Tribe", kTribes[c.tribe], true);
    Entry(p, 2, "Gender", c.gender ? "Female" : "Male", true);
    Entry(p, 3, "Look", std::to_string(c.look + 1), true);
    Entry(p, 4, "Family", TradeName(c.trade), true);
    p.Plaque(250, 326, 210, g.cursor == 5, "Ready");
    if (g.cursor == 5) p.Hand(106, 312);
    static const char* const help[] = {"Up to seven letters.", "Each tribe has its own strengths.", "LEFT, RIGHT: Choose", "LEFT, RIGHT: Choose",
                                       "Your family's trade back in the village.", "A: Join the caravan   B: Back"};
    p.Help(g.made && g.cursor == 5 ? "A: Join the party   B: Back" : help[g.cursor % 6]);
}

void DrawCamp(Painter& p, const View& v) {
    p.Panel(kPanelX, kPanelY, kPanelW, kPanelH);
    p.Title(v.caravan.name);
    for (int i = 0; i < 2; ++i) p.Crest(v.caravan.crest, 86, 94, 60);
    p.Text(156, 98, "Year " + std::to_string(v.caravan.year), kGold, 0.95f);
    p.Text(156, 122, v.caravan.out.empty() ? "The caravan is in camp." : v.caravan.party > 1 ? v.caravan.out + " and " + std::to_string(v.caravan.party - 1) + " more are travelling." : v.caravan.out + " is travelling. Set out to join in!", kCream, 0.7f);
    for (size_t i = 0; i < std::min<size_t>(v.members.size(), 8); ++i) {
        const Member& m = v.members[i];
        const float x = i % 2 ? 330.0f : 90.0f, y = 158 + float(i / 2) * 38;
        p.Face(m.tribe, m.gender, m.look, x, y, 36, m.online ? 1.0f : 0.4f);
        if (m.out && m.name == v.caravan.out) p.Crown(x + 9, y - 6, 18);
        p.Text(x + 44, y + 6, m.name, m.online ? kCream : kGrey, 0.85f);
        p.Text(x + 140, y + 10, m.out ? "travelling" : m.online ? "in camp" : "away", m.online ? kGold : kGrey, 0.6f);
    }
    if (v.members.size() > 8) p.Text(440, 98, "and " + std::to_string(v.members.size() - 8) + " more", kGrey, 0.65f);
    p.Centered(320, 306, g_journey.together ? "Several players on this PC, a controller each" : "One player on this PC", kCream, 0.7f);
    p.Text(76, 306, "<", kGold, 0.8f);
    p.Text(554, 306, ">", kGold, 0.8f);
    if (!v.caravan.where.empty()) {
        p.Plaque(320, 332, 240, g.cursor == 0, "Join Your Friends");
        p.Plaque(320, 366, 240, g.cursor != 0, "Set Out");
        p.Hand(164, g.cursor ? 352.0f : 318.0f);
        p.Help(g.cursor ? "Begin on the world map." : "Go straight to where your friends are.");
        return;
    }
    p.Plaque(320, 344, 200, true, "Set Out");
    p.Hand(184, 330);
    p.Help("A: Set out   Left/Right: Players on this PC   B: Leave");
}

void DrawDialog(Painter& p) {
    const Dialog& d = g.dialog;
    const std::vector<std::string> lines = p.Wrap(d.text, 380, 0.85f);
    const float h = std::max(120.0f, 64 + float(lines.size()) * 26 + (d.question ? 40.0f : 0)), y = 216 - h / 2;
    p.Shade(0, 0, 640, 448, 0.45f);
    p.Window(96, y, 448, h);
    for (size_t i = 0; i < lines.size(); ++i) p.Centered(320, y + 30 + float(i) * 26, lines[i], kCream, 0.85f);
    if (d.question) {
        const float by = y + h - 54;
        p.Centered(240, by, "Yes", d.choice == 0 ? kGold : kGrey);
        p.Centered(400, by, "No", d.choice == 1 ? kGold : kGrey);
        p.Hand(d.choice ? 346 : 180, by - 2);
    }
    p.Help(d.question ? "A: Decide   B: No" : "A: Continue");
}

void DrawField(Painter& p) {
    const Field& f = g.field;
    p.Shade(0, 0, 640, 448, 0.45f);
    p.Window(64, 58, 512, 320);
    p.Centered(320, 78, f.title, kGold, 0.9f);
    std::string shown = f.secret && !f.text.empty() ? std::string(f.text.size() - 1, '*') + f.text.back() : f.text;
    if (shown.size() > 30) shown = shown.substr(shown.size() - 30);
    p.Shade(100, 106, 440, 34, 0.35f);
    const bool blink = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() / 400 % 2 == 0;
    p.Text(112, 111, shown, kCream, 0.95f);
    if (blink) p.Text(112 + p.Width(shown, 0.95f) + 1, 111, "_", kGold, 0.95f);
    p.Text(478, 144, std::to_string(f.text.size()) + "/" + std::to_string(f.limit), kGrey, 0.6f);
    for (int r = 0; r < kLetterRows; ++r)
        for (int c = 0; c < kLetterColumns; ++c) {
            const bool here = f.row == r && f.column == c;
            const float x = 116 + float(c) * 34, y = 162 + float(r) * 27;
            if (here) p.Glow(x - 22, y - 5, 44, 36);
            p.Centered(x, y, std::string(1, kLetters[r][c]), here ? kGold : kCream, 0.85f);
        }
    static const char* const bottom[] = {"Space", "Erase", "Done"};
    for (int c = 0; c < 3; ++c) {
        const bool here = f.row == kLetterRows && f.column == c;
        const float x = 176 + float(c) * 144;
        if (here) { p.Glow(x - 56, 322, 112, 38); p.Hand(x - 72, 325); }
        p.Centered(x, 329, bottom[c], here ? kGold : kCream, 0.9f);
    }
    p.Help("Type on your keyboard, or A: Choose   B: Erase   START: Done");
}

} // namespace

// ---------------------------------------------------------------- the hooks' side
void OpenMenu() { g = State(); g.page = Page::Mode; g.cursor = 1; g.sound = 2; }
void CreateLocal(int player, std::vector<Character> others, std::function<void(const Character*)> done) {
    g = State();
    g.page = Page::NewCharacter;
    g.player = player; g.others = std::move(others); g.made = std::move(done);
    const auto taken = [](int trade) { return std::any_of(g.others.begin(), g.others.end(), [&](const Character& o) { return o.trade == trade; }); };
    while (g.draft.trade < 7 && taken(g.draft.trade)) ++g.draft.trade;
}
bool CreatingLocal() { return bool(g.made); }
void StopCreating() { if (g.made) { CloseField(); g = State(); } }
bool MenuOpen() { return g.page != Page::Closed; }
bool Typing() { return g_typing; }
Choice TakeChoice() { return std::exchange(g.choice, Choice::None); }
Journey& CurrentJourney() { return g_journey; }

void TypeKey(int scancode, uint32_t character) {
    std::lock_guard lock(g_keyLock);
    if (g_keys.size() < 64) g_keys.emplace_back(scancode, character);
}

void MenuInput(uint16_t pressed) {
    if (!MenuOpen()) return;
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
    if (g.page == Page::Servers && now > g.nextCheck) {
        for (const SavedServer& s : g.servers) CheckServer(s.address);
        g.nextCheck = now + std::chrono::seconds(5);
    }
    if (g.page >= Page::Caravans && !g.dialog.open && !g.made) {
        const View v = Look();
        if (!v.connected || (g.page == Page::Camp && !v.joined)) {
            const std::string why = v.trouble.empty() ? "The connection to the server was lost." : v.trouble;
            if (g.field.open) CloseField();
            Disconnect();
            while (g.page != Page::Servers && g.page != Page::Closed) Back();
            EnterServers();
            Say(why);
            return;
        }
        if (g.page == Page::Caravans && now > g.nextList && !g.field.open) { RefreshCaravans(); g.nextList = now + std::chrono::seconds(4); }
    }
    if (g.field.open) { InputField(pressed); return; }
    if (g.dialog.open) { InputDialog(pressed); return; }
    switch (g.page) {
    case Page::Closed: break;
    case Page::Mode: InputMode(pressed); break;
    case Page::Servers: InputServers(pressed); break;
    case Page::Caravans: InputCaravans(pressed); break;
    case Page::NewCaravan: InputNewCaravan(pressed); break;
    case Page::Characters: InputCharacters(pressed); break;
    case Page::NewCharacter: InputNewCharacter(pressed); break;
    case Page::Camp: InputCamp(pressed); break;
    }
}

void DrawMenu(CpuContext* ctx) {
    if (g.sound) PlaySound(ctx, std::exchange(g.sound, 0));
    if (!MenuOpen()) return;
    Painter p(ctx);
    const View v = g.page >= Page::Caravans ? Look() : View();
    switch (g.page) {
    case Page::Closed: break;
    case Page::Mode: DrawMode(p); break;
    case Page::Servers: DrawServers(p); break;
    case Page::Caravans: DrawCaravans(p, v); break;
    case Page::NewCaravan: DrawNewCaravan(p); break;
    case Page::Characters: DrawCharacters(p); break;
    case Page::NewCharacter: DrawNewCharacter(p); break;
    case Page::Camp: DrawCamp(p, v); break;
    }
    if (g.field.open) DrawField(p);
    if (g.dialog.open) DrawDialog(p);
    if (!g.busy.empty()) {
        p.Shade(0, 0, 640, 448, 0.35f);
        p.Window(150, 172, 340, 96);
        const int frame = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() / 90 % 8);
        p.Image(kArtCrystal, 172, 196, 32, 48, float(frame * 32), 0);
        p.Text(212, 209, g.busy, kCream, 0.8f);
    }
}

} // namespace FfccOnline
#endif
