// Where the online menus and caravans meet the game: the mode screen, the controller, the load menu, saving.
//
// A caravan's journey uses the game's single-player path. The world's progress comes from the caravan's copy in place
// of a memory card; the characters come from this PC and never leave it.
#include "../ffcc_rate.h"
#include "../ffcc_wide.h"
#include "../ffcc_sound_files.h"
#include "online_scale.h"
#include "online_skip.h"
#include "online_sound.h"
#include "online_draw.h"
#include "online_link.h"
#include "../ffcc_controls.h"
#include "../ffcc_menus.h"
#include "online_looks.h"
#include "online_map.h"
#include "online_make.h"
#include "online_menu.h"
#include "online_bot.h"
#include "online_options.h"
#include "online_monsters.h"
#include "online_people.h"
#include "online_prizes.h"
#include "online_share.h"
#include "online_slots.h"
#include "online_talk.h"
#include "online_update.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_8006A764(CpuContext* ctx);   // CFlatRuntime2::drawLayer
extern "C" void func_80020494(CpuContext* ctx);   // CPad::Frame
extern "C" void func_8009631C(CpuContext* ctx);   // CMenuPcs::draw
extern "C" void func_800FCFB4(CpuContext* ctx);   // CMenuPcs::CalcLoadMenu
extern "C" void func_800ED94C(CpuContext* ctx);   // CMenuPcs::CalcMainMenuSub: the wheel of the world map's menu
extern "C" void func_800EEEA0(CpuContext* ctx);   // CMenuPcs::WMChgMenu: from one page to the next
extern "C" void func_800F7EFC(CpuContext* ctx);   // CMenuPcs::DrawLoadMenu
extern "C" void func_80100B00(CpuContext* ctx);   // CMenuPcs::CalcDiaryMenu: every page of the world map's menus
extern "C" void func_8011C9C8(CpuContext* ctx);   // CGPartyObj::CheckGameOver
extern "C" void func_800C369C(CpuContext* ctx);   // CMemoryCardMan::MakeSaveData

namespace FfccOnline {
void PressPads(uint16_t buttons);
namespace {

constexpr uint32_t kGame = 0x8021EEC0u, kGameWork = kGame + 8, kCaravanWork = kGame + 0x13F0, kCharaRomTable = kGame + 0xC5A0;
constexpr uint32_t kPartySlots = kGameWork + 0x18, kTownName = kGameWork + 0x10A0;
constexpr uint32_t kMenuPcs = 0x802EA1C0u, kWorldState = kMenuPcs + 0x82C, kCardMan = 0x802F2628u, kScript = 0x80299F60u;

// Mc::SaveDat (FFCC-Decomp include/ffcc/memorycard.h).
constexpr uint32_t kSaveSize = 0x8BD0, kSaveYear = 0x20, kSaveParty = 0x30, kSaveChars = 0x14D0, kCharSize = 0x9C0, kCharsSize = 8 * kCharSize;
constexpr uint32_t kCharItems = 0x3C, kCharItemsSize = 0x80;

int g_frame = 0, g_modeSeen = -1000, g_modeSince = 0;
bool g_swallow = false;          // after the menu closes, until every button is let go
int g_friendStood = -1000;       // the last frame in which a friend was on their feet beside us
int g_press = 0;                 // frames until the held-back A press goes to the game
bool g_leaving = false;          // the mode screen is fading out after a choice
bool g_travelling = false, g_loaded = false;
bool g_settled = false;          // who plays was decided in camp, and the game has been told
int g_newcomers = 0;             // party slots whose families the world script has yet to set up
uint16_t g_before = 0;
int g_repeat = 0;
int g_noticeUntil = 0;
std::string g_notice, g_lastNotice;

uint32_t ScriptVariable(int index) {
    uint32_t values = 0;
    return ::Memory::TryRead32(kScript + 0xC, values) && values >= 0x80000000u ? values + uint32_t(ScriptNumber(index)) * 4 : 0;
}
uint32_t ReadScript(int index) { const uint32_t a = ScriptVariable(index); return a ? ::Memory::Read32(a) : 0; }

std::vector<uint8_t> ReadGuest(uint32_t addr, uint32_t size) {
    std::vector<uint8_t> out(size);
    for (uint32_t i = 0; i < size; ++i) out[i] = ::Memory::Read8(addr + i);
    return out;
}
void WriteGuest(uint32_t addr, const uint8_t* data, size_t size) { for (size_t i = 0; i < size; ++i) ::Memory::Write8(addr + uint32_t(i), data[i]); }

bool ModeScreen() { return g_frame - g_modeSeen < 4; }

// The mode screen listens 50 frames after it appears, and also remembers a press from its very first frame. A press that
// reached the game before our menu listens would go on without asking "Local or Online".
constexpr int kModeListens = 52;
// Between single and multiplayer the highlight moves at once, but the script knows the new choice only nine frames later.
constexpr int kModeMoves = 14;
int g_modeSettles = 0;           // until this frame the choice may still change
bool g_modeChosen = false;       // pressed meanwhile: it counts for what is chosen then
int g_titleLeft = -1000;         // the title was fading out after a choice
bool ModeOpens() { return ModeScreen() ? g_frame - g_modeSince < kModeListens : g_frame - g_titleLeft < 4; }
void HoldChoice() {
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t pad = 0x80244140u + 4 + i * 0x54;
        for (uint32_t at : {0u, 2u, 4u, 6u, 0xCu, 0xEu, 0x10u}) ::Memory::Write16(pad + at, uint16_t(::Memory::Read16(pad + at) & ~(kA | kStart)));
    }
}

void SendToGame() {
    // The script reads controller 1; the game keeps a merged copy in slot 5.
    for (const uint32_t pad : {0x80244140u + 4, 0x80244140u + 4 + 4 * 0x54}) {
        ::Memory::Write16(pad, uint16_t(::Memory::Read16(pad) | kA));
        ::Memory::Write16(pad + 4, uint16_t(::Memory::Read16(pad + 4) | kA));
    }
}
void SilencePads() {
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t pad = 0x80244140u + 4 + i * 0x54;
        for (uint32_t at : {0u, 2u, 4u, 6u, 0xCu, 0xEu, 0x10u}) ::Memory::Write16(pad + at, 0);
    }
}
uint16_t Held(int player, uint16_t before) {
    const uint32_t pad = 0x80244140u + 4 + uint32_t(player) * 0x54;
    uint16_t held = uint16_t(::Memory::Read16(pad) | ::Memory::Read16(pad + 2));
    const int8_t x = int8_t(::Memory::Read8(pad + 0x14)), y = int8_t(::Memory::Read8(pad + 0x15));
    if (x < -40) held |= kLeft; else if (x > 40) held |= kRight;
    if (y < -40) held |= kDown; else if (y > 40) held |= kUp;
    if (Typing()) {
        // The keyboard is also controller 1: while a key is down, it is typing.
        int count = 0;
        const bool* keys = SDL_GetKeyboardState(&count);
        if (keys && std::find(keys, keys + count, true) != keys + count) return before;
    }
    return held;
}

bool g_skipped = false;          // the opening was left early
bool g_skipWanted = false;       // ... or will be, once that can be done
bool Opening() { return !g_loaded && SceneName() == "ff44_1"; }
// What the script does at the end (jump_to_world). Near its beginning it has the next place loaded in the background, and
// that would go on into the memory of the scene that follows: the diary came out of it bent beyond recognition.
void LeaveOpening(CpuContext* ctx) {
    if (!Opening()) g_skipWanted = false;
    if (!g_skipWanted || ::Memory::Read32(kGame + 0xCB28)) return;
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    const bool loaded = GameCall(ctx, 0x80035980) && GameCall(ctx, 0x80052660);     // CMapPcs::IsLoadMapCompleted, CPartPcs::IsLoadPartCompleted
    *ctx = saved;
    if (!loaded) return;
    g_skipWanted = false; g_skipped = true;
    constexpr uint32_t kGraphic = 0x80268E90u, kBars = kGraphic + 4 + 3 * 0x2C;
    ::Memory::Write32(kBars + 0x10, 0); ::Memory::Write32(kBars, 1); ::Memory::Write32(kBars + 4, 1);        // screenSuperFade(0, 1): the film's black bars
    ::Memory::Write32(kGraphic + 0xE4, 0); ::Memory::Write32(kGraphic + 0xC0, 0);       // no motion blur, no depth blur
    PutString(kGame + 0xCB30, "ffcc_5", 16);                     // loadCFlat('ffcc_5')
    ::Memory::Write32(kGame + 0xCB28, 1);
}

bool g_following = false;
enum class Detour { None, Out, Back } g_detour = Detour::None;     // from the map to another place on it
void Notice(const std::string& text, int seconds) { g_notice = text; g_noticeUntil = g_frame + seconds * kGameRate; }

void EndJourney() {
    if (!g_travelling) return;
    g_travelling = g_loaded = g_following = false;
    g_detour = Detour::None;
    TalkJoin(false);
    MapAway("title");
    Disconnect();
    CloseMenu();                                                 // it still stands in the camp, and would take this for a lost connection
    RT_LOG(RT_TAG_OS) << "online: journey ended" << std::endl;
}

void Load(std::string scene) {
    if (scene == "world" && SceneName() == scene) { scene = "ffcc_2"; g_detour = Detour::Out; }       // the map does not survive being loaded over itself: by way of a small scene, in the dark
    PutString(kGame + 0xCB30, scene, 16);
    ::Memory::Write32(kGame + 0xCB28, 1);
    MapAsked();
}

// By which entrance somebody comes to friends who are there already. The miasma streams only know their two ends: with any
// other number we would begin below the ground, in the miasma. The Jegon River has two banks with nothing but the ferry
// between them: we come to the one where the caravan stands on our map (13 east, 40 west).
int JoinEntrance(const std::string& scene) {
    if (scene == "port_0" || scene == "port_2") {
        const uint32_t node = ReadScript(61);
        return node == 13 ? 0 : node == 40 ? 1 : 9;
    }
    return scene.rfind("stream_", 0) == 0 ? 0 : 9;
}

void Travel(const std::string& scene) {
    ::Memory::Write32(ScriptVariable(59), JoinEntrance(scene));
    ::Memory::Write32(ScriptVariable(60), 1);
    Load(scene);
}

// For tests: WIICOMPILED_ONLINE_GOTO=<scene> goes straight there from the caravan's menu.
void GoTo() {
    static const char* const scene = std::getenv("WIICOMPILED_ONLINE_GOTO");
    static const char* const after = std::getenv("WIICOMPILED_ONLINE_GOTO_AFTER");      // game frames
    static int wait = 0;
    const std::string now = SceneName();
    if (g_loaded && !now.empty() && now.find("_") != std::string::npos && now.rfind("farewell", 0) != 0) wait = -1;     // a friend took us along
    if (!scene || !g_loaded || g_newcomers || wait < 0 || (now != "farewell_0" && (now != "world" || ++wait < (after ? std::atoi(after) : 50)))) return;
    wait = -1;
    if (!std::getenv("WIICOMPILED_ONLINE_GOTO_FRONT")) { Travel(scene); return; }
    ::Memory::Write32(ScriptVariable(59), 0);                   // by the front door: its opening included
    ::Memory::Write32(ScriptVariable(60), 0);
    Load(scene);
}

// "Join your friends": from the world map straight to their scene, and after them if they have moved on meanwhile.
int g_followed = 0, g_followedAt = 0, g_mapSince = 0;
bool g_caughtUp = false;                                          // we have been where we followed them to
// A meeting on the road is over in a moment and leads back to the map: whoever is late waits for the others there. Sent
// after them, each would fetch the others back into it, for ever.
bool OnlyMeeting(const std::string& scene) { return scene.rfind("kai_", 0) == 0; }
void FollowFriends() {
    if (g_detour == Detour::Out && SceneName() == "ffcc_2") { Load("world"); g_detour = Detour::Back; }
    if (g_detour == Detour::Back && SceneName() == "world") g_detour = Detour::None;
    if (g_detour != Detour::None) return;
    if (SceneName() == "ffcc_2") { g_following = false; g_mapSince = 0; return; }      // everybody has fallen: that page is left by its own way, which gives the health back
    if (std::string scene; g_loaded && !g_newcomers && TakeTravel(scene)) { g_following = false; Load(scene); return; }
    // Whoever is through with a level waits on the map for those who still choose their prizes there.
    const bool choosing = [] { const std::string from = PrizesFrom(SceneName()); return !from.empty() && from == Look().caravan.where; }();
    if (choosing && SceneName() == "world") return;
    if (!g_following && g_loaded && !g_newcomers && MapStray()) { g_following = true; g_followed = 0; g_caughtUp = false; }
    if (!g_following || !g_loaded || g_newcomers) { g_mapSince = 0; return; }
    const std::string now = SceneName(), where = Look().caravan.where;
    if (now == "farewell_0" || now == "world") {
        if (std::exchange(g_caughtUp, false)) { g_following = false; g_followed = g_mapSince = 0; TalkJoin(false); return; }      // it is behind us
        if (OnlyMeeting(where)) return;
        if (++g_mapSince < 50 || (g_followed && g_frame - g_followedAt < 250)) return;
        if (!where.empty()) { ++g_followed; g_followedAt = g_frame; g_mapSince = 0; RT_LOG(RT_TAG_OS) << "online: after the friends to " << where << std::endl; TalkJoin(); Travel(where); }
        else if (g_mapSince > 250) { g_following = false; Notice("Your friends are on the world map.", 6); }
        return;
    }
    if (now.empty()) return;
    if (std::exchange(g_mapSince, 0) && !g_followed) g_following = false;      // left the map in another way: with them, or as their host
    if (!g_followed) return;
    if (now != "ffcc_2" && now == where) g_caughtUp = true;
    if (!TalkJoining() || g_frame - g_followedAt > 2500) { g_following = false; TalkJoin(false); return; }
    if (!where.empty() && !OnlyMeeting(where) && where != now && g_followed < 4 && g_frame - g_followedAt > 250) { ++g_followed; g_followedAt = g_frame; Travel(where); }
}

// After everybody has fallen, each player leaves the game over page ("ffcc_2") in their own time. Whoever continues first
// starts the area again. If friends are on their way already, we go to them instead of starting alone.
std::string ContinueWith(const std::string& next) {
    const Caravan caravan = Look().caravan;                      // we are nowhere on that page, so these are the others
    const std::string to = !caravan.where.empty() ? caravan.where : caravan.onMap ? "world" : "";
    if (to.empty()) {
        // Whoever came by "Join" entered at the friends' entrance, which is anywhere. A new start is at the front door, where the chalice is.
        if (::Memory::Read32(ScriptVariable(59)) == 9) { ::Memory::Write32(ScriptVariable(59), 0); ::Memory::Write32(ScriptVariable(60), 0); }
        return next;
    }
    if (to != next) {
        ::Memory::Write32(ScriptVariable(59), JoinEntrance(to));
        ::Memory::Write32(ScriptVariable(60), 1);
        if (to.substr(0, to.find('_')) != next.substr(0, next.find('_'))) ForgetLevel();
    }
    if (to != "world") { g_following = true; g_caughtUp = false; g_followed = 1; g_followedAt = g_frame; TalkJoin(true, true); }
    RT_LOG(RT_TAG_OS) << "online: continues with the friends in " << to << std::endl;
    return to;
}

void HoldPads() {
    SilencePads();
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t pad = 0x80244140u + 4 + i * 0x54;
        for (const uint32_t at : {8u, 0xAu, 0x12u, 0x14u, 0x16u}) ::Memory::Write16(pad + at, 0);
        for (uint32_t at = 0x18; at < 0x30; at += 4) ::Memory::Write32(pad + at, 0);
    }
}

// ---- local multiplayer's roster: characters are made one after the other, full screen. The game asked a handheld for them.
struct Making { uint32_t player; int slot; bool made = false; Character who; };
std::vector<Making> g_making;
uint16_t g_makeBefore = 0;       // what its player held a frame ago
Making g_made[4] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}};
uint32_t RosterEntry(uint32_t player) { return ::Memory::Read32(kMenuPcs + 0x828) + player * 0x10; }

bool MakeLocal() {
    while (!g_making.empty() && ::Memory::Read8(RosterEntry(g_making.front().player) + 0xB) == 0) { StopCreating(); g_making.erase(g_making.begin()); }     // no longer wanted
    if (g_making.empty()) return false;
    const uint32_t player = g_making.front().player;
    if (!CreatingLocal()) {
        CreateLocal(int(player), g_making.front().slot, [player](const Character* c) {
            if (c) { g_made[player].who = *c; g_made[player].made = true; ::Memory::Write8(RosterEntry(player) + 0xC, 1); }      // SetCMakeEnd
            else ::Memory::Write8(RosterEntry(player) + 0xB, 0);
            g_making.erase(g_making.begin());
        });
        g_makeBefore = 0xFFFF;
    } else {
        static int held = 0;
        uint16_t now = 0;
        for (const uint32_t port : {0u, player}) {               // player 1 can always help out
            const uint32_t pad = 0x80244140u + 4 + port * 0x54;
            const int8_t x = int8_t(::Memory::Read8(pad + 0x14)), y = int8_t(::Memory::Read8(pad + 0x15));
            now |= uint16_t(::Memory::Read16(pad) | (x < -40 ? kLeft : x > 40 ? kRight : 0) | (y < -40 ? kDown : y > 40 ? kUp : 0));
        }
        held = now && now == g_makeBefore ? held + 1 : 0;
        MenuInput(uint16_t((now & ~g_makeBefore) | (held > 8 && held % 2 == 0 ? now & (kUp | kDown | kLeft | kRight) : 0)));
        g_makeBefore = now;
    }
    HoldPads();
    return true;
}

// ---- "Join" on the web page. The game goes to the mode screen by itself, and the menu does the rest.
JoinLink g_link;
bool g_linked = false;           // on the way there
bool g_playing = false;          // past the title: a game that was started there may be under way
int g_linkedAt = 0, g_linkNews = -1;
bool AtTitle() {
    uint32_t title = 0;
    return !g_loaded && ::Memory::TryRead32(kWorldState, title) && title >= 0x80000000u && ::Memory::Read32(kMenuPcs + 0x740) == 1 && ::Memory::Read16(title + 0x1C) == 6;
}
void LinkFrame() {
    if (AtTitle()) g_playing = false; else if (ModeScreen()) g_playing = true;
    const bool busy = g_travelling || (g_playing && (g_leaving || !ModeScreen()));
    if (JoinLink l; g_frame % 10 == 0 && TakeLink(l)) {
        ShowWindow();
        g_link = l; g_linked = true; g_linkedAt = g_frame;
        RT_LOG(RT_TAG_OS) << "online: a link to a caravan" << (busy ? ", but a game is under way" : "") << std::endl;
    }
    if (g_linked && busy) { g_linked = false; g_linkNews = g_frame + 200; }
    if (g_linked && g_frame - g_linkedAt > 3000) g_linked = false;
}
bool LinkGoes() {                // START past the opening, A at the title
    if (!g_linked || g_playing || ModeScreen()) return false;
    if (g_frame - g_titleLeft > 75 && g_frame % 20 == 0) PressPads(AtTitle() ? uint16_t(kA | kStart) : uint16_t(kStart));
    return true;
}
void DrawLinkNews(CpuContext* ctx) {
    if (g_frame > g_linkNews) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);     // see DrawNotice
    const std::string line = "To join a caravan from the web page, go back to the title first, then use the link again.";
    const float w = p.Width(line, 0.7f) + 32;
    p.Shade(320 - w / 2, 146, w, 28, 0.8f);
    p.Line(320, 160, line, kGold, 0.7f, 0.5f);
}

// ---- "Update available", above New Game. The title's own menu knows two places (m_cardChannel); in a third one, it lights neither.
constexpr uint16_t kNowhere = 5;
bool g_onUpdate = false;
int g_updateOpened = -1000;      // the browser was sent there
int g_updateSound = 0;
bool UpdateFrame(uint16_t down, uint16_t moves) {                // true: the title hears nothing of this press
    if (!AtTitle()) { g_onUpdate = false; return false; }
    LookForUpdate();
    LookForServers();
    const uint32_t title = ::Memory::Read32(kWorldState);
    const auto go = [title](uint16_t place) {                    // as CalcTitleMenu does it
        ::Memory::Write16(title + 0x26, place);
        ::Memory::Write16(title + 0x24, 0); ::Memory::Write16(title + 0x12, 0); ::Memory::Write8(title + 9, 0);
    };
    if (::Memory::Read16(title + 0x10) != 2 || ::Memory::Read16(title + 0x18) || g_linked || NewerGame().empty()) {
        if (g_onUpdate) go(0);
        g_onUpdate = false;
        return false;
    }
    const uint16_t place = ::Memory::Read16(title + 0x26);
    if (!g_onUpdate) {
        if (!(moves & (place ? kDown : kUp))) return false;
        g_onUpdate = true; g_updateSound = 1;
        go(kNowhere);
    } else if (moves & (kUp | kDown)) {
        g_onUpdate = false; g_updateSound = 1;
        go(moves & kUp ? 1 : 0);
    } else if (down & (kA | kStart) && g_frame - g_updateOpened > 50) {
        g_updateOpened = g_frame; g_updateSound = 2;
        OpenDownloads();
    }
    if (down | moves) ::Memory::Write16(title + 0x22, 0);        // not idle: the film waits
    return true;
}
void DrawUpdate(CpuContext* ctx) {
    if (g_updateSound && !FfccSmooth::Drawing()) PlaySound(ctx, std::exchange(g_updateSound, 0));
    if (!AtTitle() || ::Memory::Read16(::Memory::Read32(kWorldState) + 0x10) != 2) return;
    const std::string version = NewerGame();
    if (version.empty()) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);     // see DrawNotice
    p.Plaque(500, 40, 240, g_onUpdate, "Update Available");
    p.Line(500, 76, g_frame - g_updateOpened < 125 ? "The download page is open in your browser." : "v" + version, kCream, 0.6f, 0.5f);
    if (g_onUpdate) p.Hand(352, 46);
}

void DrawVersion(CpuContext* ctx) {
    if (!AtTitle() && !ModeScreen()) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);     // see DrawNotice
    p.Line(626, 436, std::string("v") + kVersion, kCream, 0.6f, 1, 0.85f);
}

void PadFrame() {
    ++g_frame;
    LinkFrame();
    if (MakeLocal()) return;
    GoTo();
    FollowFriends();
    if (g_travelling && g_loaded && FriendStanding(SceneName())) g_friendStood = g_frame;
    if (g_loaded) {
        uint32_t world = 0;
        if (::Memory::TryRead32(kWorldState, world) && world >= 0x80000000u && ::Memory::Read32(kMenuPcs + 0x740) == 1 &&
            ::Memory::Read16(world + 0x1C) == 6) EndJourney();       // back at the title
    }
    if (uint32_t title = 0; !g_loaded && ::Memory::TryRead32(kWorldState, title) && title >= 0x80000000u && ::Memory::Read32(kMenuPcs + 0x740) == 1 &&
                            ::Memory::Read16(title + 0x1C) == 6 && ::Memory::Read16(title + 0x10) == 3) g_titleLeft = g_frame;
    const uint16_t held = Held(0, g_before), down = uint16_t(held & ~g_before);
    g_repeat = held && held == g_before ? g_repeat + 1 : 0;
    const uint16_t repeats = g_repeat > 8 && g_repeat % 2 == 0 ? uint16_t(held & (kUp | kDown | kLeft | kRight)) : 0;
    g_before = held;

    static const int test = std::getenv("WIICOMPILED_SKIP_OPENING") ? std::atoi(std::getenv("WIICOMPILED_SKIP_OPENING")) : 0;     // for tests: in this frame of it
    static int openingFor = 0;
    openingFor = Opening() ? openingFor + 1 : 0;
    if (Opening() && ((down & kStart && !g_travelling) || (test && openingFor == test))) g_skipWanted = true;

    if (UpdateFrame(down, uint16_t(down | repeats))) { SilencePads(); return; }
    if (g_press > 0 && --g_press == 0) { SendToGame(); return; }
    if (g_press > 0) { SilencePads(); return; }
    if (LinkGoes()) return;
    if (g_swallow) { if (held) { SilencePads(); return; } g_swallow = false; }
    if (g_loaded && TalkHolding()) { HoldPads(); return; }
    if (uint16_t buttons = held; g_loaded && MapPads(buttons)) {
        static uint16_t last = 0;
        HoldPads();
        for (const uint32_t pad : {0x80244140u + 4, 0x80244140u + 4 + 4 * 0x54}) { ::Memory::Write16(pad, buttons); ::Memory::Write16(pad + 4, uint16_t(buttons & ~last)); }
        last = buttons;
        return;
    }
    if (!ModeScreen()) g_modeChosen = false;
    if (ModeScreen() && !MenuOpen() && down & (kUp | kDown | kLeft | kRight))
        g_modeSettles = std::max(g_frame, g_modeSince + kModeListens) + kModeMoves;
    if (ModeOpens()) { HoldChoice(); g_before &= uint16_t(~(kA | kStart)); g_leaving = false; if (!MenuOpen()) return; }        // still held when it listens: pressed then
    if (!ModeScreen()) { g_leaving = false; return; }
    if (g_leaving) return;
    if (g_linked && (MenuOpen() || ReadScript(2009) == 1)) { g_linked = false; g_swallow = false; OpenByLink(g_link); g_link = JoinLink(); }

    if (MenuOpen()) {
        static std::array<uint16_t, 4> before{};
        static std::array<int, 4> same{};
        std::array<uint16_t, 4> pressed{uint16_t(down | repeats)};
        const int who = MenuPlayer();
        for (int i = 1; i < 4; ++i) {
            const uint16_t now = Held(i, before[size_t(i)]);
            same[size_t(i)] = now && now == before[size_t(i)] ? same[size_t(i)] + 1 : 0;
            pressed[size_t(i)] = uint16_t((now & ~before[size_t(i)]) | (i == who && same[size_t(i)] > 8 && same[size_t(i)] % 2 == 0 ? now & (kUp | kDown | kLeft | kRight) : 0));
            before[size_t(i)] = now;
        }
        MenuInput(uint16_t(pressed[0] | pressed[size_t(who)]));             // player 1 can always help out
        if (who == 0) for (int i = 1; i < 4 && MenuPlayer() == 0; ++i) if (pressed[size_t(i)]) MenuOther(i, pressed[size_t(i)]);
        SilencePads();
        const Choice choice = TakeChoice();
        if (choice == Choice::Local) { g_press = 4; g_leaving = true; }
        if (choice == Choice::SetOut) {
            // Into the game's own "load" path: CalcLoadMenu below brings the caravan's progress.
            const bool together = CurrentJourney().Players() > 1 || std::getenv("WIICOMPILED_ONLINE_PARTY");
            g_travelling = true;
            g_loaded = g_settled = false;
            g_following = CurrentJourney().join; g_followed = 0; g_caughtUp = false;
            ::Memory::Write32(ScriptVariable(2010), together ? 1 : 0);
            ::Memory::Write32(ScriptVariable(2011), CurrentJourney().opening ? 0 : 1);     // 0: the game's own new game, opening included
            g_press = 4; g_leaving = true;
        } else if (!MenuOpen()) g_swallow = true;
        return;
    }
    if (ReadScript(2009) != 1) return;
    const bool chosen = down & (kA | kStart);
    if (g_frame < g_modeSettles) { HoldChoice(); g_modeChosen |= chosen; return; }
    if (!chosen && !g_modeChosen) return;
    if (ReadScript(2010) == 1) { OpenMenu(); SilencePads(); }
    else if (g_modeChosen) SendToGame();
    g_modeChosen = false;
}

// ---- the caravan's progress into the game
} // namespace
void MakeCharacter(CpuContext* ctx, const Character& c, uint32_t slot) {       // CMenuPcs::SetSingMakeChara
    const uint32_t work = kCaravanWork + slot * 0xC30;
    const int base = c.gender + c.tribe * 2;
    GameCall(ctx, 0x800A29DC, work);                             // LoadInit
    ::Memory::Write32(work + 0x3A4, 1);
    ::Memory::Write32(work + 0x3A8, 0x101);
    ::Memory::Write32(work + 0x3AC, uint32_t(c.trade));
    PutString(work + 0x3CA, c.name, 17);
    ::Memory::Write16(work + 0x3E0, uint16_t(c.tribe));
    ::Memory::Write16(work + 0x3E4, uint16_t(c.look));
    ::Memory::Write16(work + 0x3E2, uint16_t(c.gender));
    ::Memory::Write16(work + 0x14, uint16_t(c.tribe * 200 + 100 + c.gender * 100 + c.look));
    GameCall(ctx, 0x800A27B0, work, uint32_t(base), ::Memory::Read32(kCharaRomTable) + uint32_t(base) * 0x1D0, uint32_t(c.look));   // Init
    GameCall(ctx, 0x800A293C, work);                             // LoadFinished
}
void PressPads(uint16_t buttons) {                               // CPad::PadInput: held, newly pressed, repeated
    SilencePads();
    if (buttons) for (const uint32_t pad : {0x80244140u + 4, 0x80244140u + 4 + 4 * 0x54})
        for (const uint32_t at : {0u, 4u, 0x10u}) ::Memory::Write16(pad + at, buttons);
}
namespace {

void LoadJourney(CpuContext* ctx) {
    Journey& j = CurrentJourney();
    const bool fresh = j.progress.size() != kSaveSize;
    if (fresh) {
        GameCall(ctx, 0x8001551C, kGame);                        // InitNewGame
        PutString(kTownName, j.caravan.name, 16);
        GameCall(ctx, 0x8001458C, kGame);                        // LoadInit: nobody in the caravan yet
    }
    GameCall(ctx, 0x800C4738, kCardMan);                         // CreateMcBuff
    const uint32_t save = ::Memory::Read32(kCardMan + 0x14);
    if (fresh) { ctx->gpr[3] = kCardMan; func_800C369C(ctx); GameCall(ctx, 0x800C1F20, kCardMan); }   // MakeSaveData, DecodeData
    else {
        WriteGuest(save, j.progress.data(), j.progress.size());
        // Friends may play another version of the game, and theirs may have saved last.
        for (uint32_t i = 0; i < 4; ++i) ::Memory::Write8(save + 0xC + i, uint8_t(kSaveVersion[i]));
        ::Memory::Write8(save + 0x10, uint8_t(kSaveRegion)); ::Memory::Write8(save + 0x12, kSaveFlags);
    }

    const bool known = j.who.data.size() == kCharsSize + 16;
    if (known) {
        WriteGuest(save + kSaveChars, j.who.data.data(), kCharsSize);
        for (uint32_t i = 0; i < 4; ++i) ::Memory::Write32(save + kSaveParty + i * 4, uint32_t(j.party[i]));
    }
    GameCall(ctx, 0x8001458C, kGame);
    GameCall(ctx, 0x800C2DBC, kCardMan);                         // SetLoadData
    GameCall(ctx, 0x80014540, kGame);                            // LoadFinished
    GameCall(ctx, 0x800C46F8, kCardMan);                         // DestroyMcBuff
    if (!known) {
        MakeCharacter(ctx, j.who, 0);
        g_newcomers = 1;
        // For tests: a caravan of several from the start.
        static const char* const more = std::getenv("WIICOMPILED_ONLINE_PARTY");
        const uint32_t party = more ? std::clamp<uint32_t>(uint32_t(std::atoi(more)), 1, 4) : 1;
        for (uint32_t i = 1; i < party; ++i) {
            Character c = j.who;
            c.name = i == 1 ? "Bram" : i == 2 ? "Lys" : "Odo"; c.tribe = int(i - 1); c.gender = int(i & 1); c.look = int(i);
            MakeCharacter(ctx, c, i);
            g_newcomers |= 1 << i;
        }
        for (uint32_t i = 0; i < 4; ++i) ::Memory::Write32(kPartySlots + i * 4, more ? i < party ? i : 0xFFFFFFFFu : uint32_t(j.party[i]));
    }
    for (const Character& m : j.who.mates) {                      // made in camp a moment ago
        if (std::find(j.party.begin(), j.party.end(), m.slot) == j.party.end() || InRecord(j.who.data, m.slot)) continue;
        MakeCharacter(ctx, m, uint32_t(m.slot));
        g_newcomers |= 1 << m.slot;
    }
    RT_LOG(RT_TAG_OS) << "online: caravan loaded (" << (fresh ? "new" : "stored") << " progress, " << (known ? "known" : "new")
                      << " character, party slot " << int32_t(::Memory::Read32(kPartySlots)) << ")" << std::endl;
}

void ShowParty(CpuContext* ctx) {                                // on the world map's caravan menu
    GameCall(ctx, 0x800EEC84, kMenuPcs);                         // ChgAllModel
    const uint32_t world = ::Memory::Read32(kWorldState);
    for (uint32_t i = 0; i < 4; ++i) {
        const uint16_t slot = uint16_t(::Memory::Read32(kPartySlots + i * 4));
        ::Memory::Write16(world + 0x36 + i * 2, slot);
        ::Memory::Write16(world + 0x3E + i * 2, slot);
    }
}

void SetUpFamilies(CpuContext* ctx) {
    if (!g_travelling || !g_loaded || !g_newcomers || ::Memory::Read16(::Memory::Read32(kWorldState) + 0x1C) > 1) return;
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    for (uint32_t slot = 0; slot < 8; ++slot)
        if (g_newcomers >> slot & 1) GameCall(ctx, 0x800F6AB0, kMenuPcs, 0, slot, 0);     // CallWorldParam: setCharaMakeEnd
    g_newcomers = 0;
    *ctx = saved;
    RT_LOG(RT_TAG_OS) << "online: family set up" << std::endl;
}

// The opening runs "ff44_1" (the story) and then "ffcc_5" (naming the town) before the world map. An online caravan
// has its name already, so the second one is skipped; what it leaves for the world map is done here.
void SceneChange(CpuContext* ctx, uint32_t name) {
    std::string next;
    for (uint32_t i = 0; i < 15; ++i) { const char c = char(::Memory::Read8(name + i)); if (!c) break; next += c; }
    if (g_travelling && g_loaded && next != "world" && SceneName() == "ffcc_2") {
        if (const std::string to = ContinueWith(next); to != next) { next = to; PutString(name, next, 16); }
    }
    if (g_travelling && g_loaded) if (const std::string to = MapLeaving(next); to != next) { next = to; PutString(name, next, 16); }
    SoundLeaving(ctx);
    if (next == "ffcc_5" && (std::exchange(g_skipped, false) || (g_travelling && !g_loaded))) FfccSoundFiles::LeaveOpening(ctx);
    if (!g_travelling || g_loaded || next != "ffcc_5") return;
    PutString(name, "world", 16);
    LoadJourney(ctx);
    for (const int i : {0, 1, 2, 3, 4, 5}) ::Memory::Write32(ScriptVariable(i), 0);
    ::Memory::Write32(ScriptVariable(59), 65535);                // from the beginning: the first page of the diary
    ::Memory::Write32(ScriptVariable(61), 65535);
    ::Memory::Write32(ScriptVariable(60), 1);
    g_loaded = true;
    RT_LOG(RT_TAG_OS) << "online: the opening is over" << std::endl;
}

bool KeepCharacters(const std::vector<uint8_t>& data) {
    Journey& j = CurrentJourney();
    j.who.data.assign(data.begin() + kSaveChars, data.begin() + kSaveChars + kCharsSize);
    j.who.data.insert(j.who.data.end(), data.begin() + kSaveParty, data.begin() + kSaveParty + 16);
    std::erase_if(j.who.mates, [&](const Character& m) { return InRecord(j.who.data, m.slot); });
    return SaveCharacter(j.who);
}

// The host has saved. Our characters have to fit the caravan's progress when it goes on from there, so they are kept as well.
void KeepWithHost(CpuContext* ctx) {
    static int heard = 0;
    const int now = Look().heard;
    if (now <= heard) { heard = now; return; }
    if (!g_travelling || !g_loaded || g_newcomers) { heard = now; return; }
    if (::Memory::Read32(kCardMan + 0x14)) return;               // the game is saving itself: afterwards
    heard = now;
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    GameCall(ctx, 0x800C4738, kCardMan);                         // CreateMcBuff
    if (const uint32_t save = ::Memory::Read32(kCardMan + 0x14)) {
        ctx->gpr[3] = kCardMan; func_800C369C(ctx);              // MakeSaveData
        GameCall(ctx, 0x800C1F20, kCardMan);                     // DecodeData
        const bool kept = KeepCharacters(ReadGuest(save, kSaveSize));
        GameCall(ctx, 0x800C46F8, kCardMan);                     // DestroyMcBuff
        Notice(kept ? "The host has saved. Your character is saved, too." : "Your character could not be saved to this PC!", kept ? 5 : 8);
        RT_LOG(RT_TAG_OS) << "online: the host has saved, our characters " << (kept ? "are kept" : "could not be kept") << std::endl;
    }
    *ctx = saved;
}

// The save just made for the memory card, split: the world to the caravan's copy, the characters to this PC.
void KeepProgress(CpuContext* ctx) {
    Journey& j = CurrentJourney();
    const uint32_t save = ::Memory::Read32(kCardMan + 0x14);
    GameCall(ctx, 0x800C1F20, kCardMan);                         // DecodeData
    std::vector<uint8_t> data = ReadGuest(save, kSaveSize);
    GameCall(ctx, 0x800C1FF0, kCardMan);                         // EncodeData: exactly undoes it
    const bool kept = KeepCharacters(data);
    std::memset(data.data() + kSaveChars, 0, kCharsSize);
    std::memset(data.data() + kSaveParty, 0xFF, 16);
    for (uint32_t i = 0; i < 8; ++i) std::memset(data.data() + kSaveChars + i * kCharSize + kCharItems, 0xFF, kCharItemsSize);
    j.progress = data;
    const int year = int(::Memory::Read32(kGameWork + 8));
    if (!StoreProgress(data, std::clamp(year, 1, 9999))) Notice("The caravan's progress could not be saved to this PC!", 10);
    if (!kept) Notice("Your character could not be saved to this PC!", 8);
    RT_LOG(RT_TAG_OS) << "online: progress handed over, year " << year << std::endl;
}

} // namespace

// Where Z opens the caravan's options: on the map, and with player 1's menu open.
bool OnMap() {
    uint32_t world = 0;
    return ::Memory::Read32(kMenuPcs + 0x740) == 1 && ::Memory::TryRead32(kWorldState, world) && world >= 0x80000000u && ::Memory::Read8(kMenuPcs + 0xD) != 0 &&
           ::Memory::Read16(world + 0x1C) == 4 && ::Memory::Read16(world + 0x10) == 2 && ::Memory::Read8(kMenuPcs + 0x13) == 0;      // m_wmMenuRequest, m_menuMode, m_mainState, m_wmMoveExit
}
namespace {
bool OptionsHere() { return g_travelling && g_loaded && !PrizesOpen() && (FfccMenus::Open(0) || OnMap()); }

// On the map: who plays on this PC, and how to get to where that is changed ("Set Out" on the wheel). The game never says.
void DrawParty(CpuContext* ctx) {
    if (!OnMap() || FfccMenus::Paused()) return;
    const std::string words = FfccControls::Hint("B: Party & Menu");
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);
    std::vector<uint32_t> works;
    for (uint32_t i = 0; i < 4; ++i)
        if (const uint32_t slot = ::Memory::Read32(kPartySlots + i * 4); slot < 8) works.push_back(kCaravanWork + slot * 0xC30);
    // Below the bar, whose own line is long in Japanese, and before the hint in the middle (OptionsDraw).
    const float size = p.Width(words, 0.6f) + 20 + float(works.size()) * 22, x = 232 - size;
    p.Shade(x, 426, size, 20, 0.6f);
    for (size_t i = 0; i < works.size(); ++i)
        p.Face(::Memory::Read16(works[i] + 0x3E0) & 3, ::Memory::Read16(works[i] + 0x3E2) & 1, ::Memory::Read16(works[i] + 0x3E4) & 3, x + 8 + float(i) * 22, 426, 20);
    p.Line(x + 10 + float(works.size()) * 22, 436, words, kCream, 0.6f);
}

// What is wrong with the connection, for as long as it is; short hiccups are nobody's business.
std::string LineTrouble(const View& v) {
    static int since = 0;
    static bool told = false;
    std::string out;
    if (!v.connected) out = v.away ? "Connection lost. Trying to get back to your friends..." : "No connection to the server. Your progress is saved on this PC.";
    else if (!v.joined) out = "You have left the caravan online. Your progress is saved on this PC.";
    else if (v.silentMs > 6000) out = "Connection problem: no answer for " + std::to_string(v.silentMs / 1000) + " seconds";
    if (out.empty()) { since = 0; if (std::exchange(told, false)) Notice("Connected again.", 4); return out; }
    if (!since) since = g_frame;
    if (v.connected || g_frame - since > 40) told = true; else out.clear();
    return out;
}

void DrawNotice(CpuContext* ctx) {
    static bool opening = false;
    if (Opening() != opening) { opening = !opening; if (opening && !(g_travelling && CaravanPlayers() > 1)) Notice(FfccControls::Hint("START: Skip the opening"), 6); }
    if (!g_travelling || (!g_loaded && !opening)) return;
    static bool waiting = false;
    static int stored = 0;
    const View v = Look();
    const bool stuck = v.unsent && !v.connected;
    if (stuck && !waiting) Notice("The server is out of reach. Your progress is saved on this PC and sent later.", 6);
    static std::string leader;
    if (v.leader != leader && !v.leader.empty()) Notice(v.leader + " leads the caravan and stores its progress. Your characters are saved.", 6);
    leader = v.leader;
    if (v.stored > stored) Notice("The caravan's progress is saved, and every traveller has it.", 5);
    waiting = stuck;
    stored = v.stored;
    if (!v.trouble.empty() && v.trouble != g_lastNotice) { g_lastNotice = v.trouble; Notice(v.trouble, 10); }
    const float dark = g_detour != Detour::None ? 1.0f : MapFade();
    ShareDark(ctx);
    const std::string line = LineTrouble(v);
    if (g_frame > g_noticeUntil && dark <= 0 && line.empty()) return;
    Painter p(ctx);
    if (dark > 0) p.Shade(0, 0, 640, 448, dark);
    p.Text(-200, -200, " ", kCream, 0.7f);     // the game leaves its font in another mode; measure in ours
    if (!line.empty()) {
        const float w = p.Width(line, 0.7f) + 32;
        p.Shade(320 - w / 2, 46, w, 28, 0.8f);
        p.Line(320, 60, line, kGold, 0.7f, 0.5f);
    }
    if (g_frame > g_noticeUntil) return;
    const float w = p.Width(g_notice, 0.7f) + 32;
    p.Shade(320 - w / 2, 14, w, 28, 0.7f);
    p.Line(320, 28, g_notice, kCream, 0.7f, 0.5f);
}

} // namespace

void ShowNotice(const std::string& text, int seconds) { Notice(text, seconds); }

std::string TradeName(int trade) {
#if FFCC_JAPAN                      // our own menus are in English
    static const char* const names[8] = {"Blacksmith", "Tailor", "Farmer", "Rancher", "Miller", "Fisherman", "Merchant", "Alchemist"};
    return names[trade & 7];
#else
    std::string out;
    uint32_t text = 0;
    if (::Memory::TryRead32(0x80214140u + uint32_t(trade & 7) * 4, text) && text >= 0x80000000u && text < 0x81800000u)
        for (uint32_t i = 0; i < 16; ++i) { const char c = char(::Memory::Read8(text + i)); if (!c) break; out += c; }
    return out;
#endif
}

} // namespace FfccOnline

using namespace FfccOnline;

// Saves made on a journey stay apart from the player's own memory card.
std::filesystem::path FfccOnlineCardFolder() { return g_travelling ? CardFolder(CurrentJourney().caravan.id) : std::filesystem::path(); }
bool FfccSoloOnTitle() { return ModeScreen() && ReadScript(2010) == 0; }
bool FfccOnlineTravelling() { return g_travelling && g_loaded; }
bool FfccOnlineOut() { return g_travelling && (g_loaded || Opening()); }      // the opening included
void FfccOnlineSceneChange(CpuContext* ctx, uint32_t name) { SceneChange(ctx, name); }

// The scripts or a friend's leaving have made the whole picture dark: CGraphicPcs::m_screenFade, all but the second, which is a blur.
static bool PictureBlack() {
    for (const uint32_t i : {0u, 2u, 3u}) if (const uint32_t at = 0x80268E90u + 4 + i * 0x2C; ::Memory::Read32(at + 0x10) && !::Memory::Read32(at)) return true;
    return ShareFade() >= 1;
}

// A message window comes next: the friends' names belong under it.
void FfccOnlineNamesBelow(CpuContext* ctx) {
    if (PrizesOpen() || PictureBlack()) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    PeopleNames(ctx);
    Painter(ctx).Ready();
    *ctx = *registers;
}

extern "C" void online_draw_8009631c(CpuContext* ctx) {
    constexpr uint32_t kStep = 0x80244340u + 0x1254;
    const uint32_t step = ::Memory::Read32(kStep);
    if (FfccMenus::Paused()) ::Memory::Write32(kStep, 0);        // the menus say it: no "PAUSE" across the screen
    PrizesPlaces(true);
    PeopleNoNames();
    func_8009631C(ctx);
    ::Memory::Write32(kStep, step);
    const bool black = PictureBlack();
    if (PrizesOpen()) { Painter p(ctx); PrizesDraw(p); } else if (!black) PeopleNames(ctx);
    PrizesPlaces(false);
    if (g_travelling && g_loaded && !PrizesOpen() && !black) MapDraw(ctx);
    FfccMenus::Draw(ctx);
    DrawParty(ctx);
    if (CreatingLocal()) DrawMenu(ctx);
    SlotsFrame(ctx);
    MakeFrame(ctx);
    DrawNotice(ctx);
    DrawLinkNews(ctx);
    SkipDraw(ctx);
    DrawVersion(ctx);
    DrawUpdate(ctx);
    OptionsDraw(ctx, OptionsHere() && !LooksOpen());
    LooksDraw(ctx, OnMap(), OptionsHere());
    FfccControls::Draw(ctx, ModeScreen() && !MenuOpen());
}
REGISTER_NATIVE_FUNCTION_AS(0x8009631C, online_draw_8009631c, "online_draw_8009631c");

extern "C" void online_pad_80020494(CpuContext* ctx) {
    FfccMenus::RestorePads();
    func_80020494(ctx);
    // The game stands still when somebody at every PC here is in a menu.
    const Scene around = g_travelling && g_loaded ? Around() : Scene();
    bool alone = true, menus = true;
    for (const Traveller& t : around.others) {
        if (t.caravan != around.caravan || t.actors.empty()) continue;
        alone = false;
        menus &= std::any_of(t.actors.begin(), t.actors.end(), [](const Actor& a) { return a.menu; });
    }
    SkipPads(FfccOnlineOut());
    OptionsFrame();
    const bool options = OptionsHere() && !LooksOpen();
    OptionsPads(ctx, options);
    LooksPads(ctx, OnMap(), options);
    FfccMenus::Frame(ctx, menus, alone);
    if (FfccMenus::Paused() && g_travelling && g_loaded) PeopleWaiting();
    BotFrame(ctx);
    PadFrame();
    KeepWithHost(ctx);
    LeaveOpening(ctx);
    if (SkipPress() && Opening()) g_skipWanted = true;
}
REGISTER_NATIVE_FUNCTION_AS(0x80020494, online_pad_80020494, "online_pad_80020494");

extern "C" {
void online_wantcharacter(uint32_t, uint32_t player, uint32_t slot) {
    if (player > 3) return;
    g_made[player] = {player, int(slot)};
    g_making.push_back(g_made[player]);
}
void online_getcharacter(uint32_t, uint32_t player, uint32_t out) {          // GbaCMakeInfo
    const Making& m = g_made[player & 3];
    for (uint32_t i = 0; i < 0x20; ++i) ::Memory::Write8(out + i, 0);
    ::Memory::Write8(out, 1);
    ::Memory::Write8(out + 6, uint8_t(m.slot));
    ::Memory::Write8(out + 0x18, m.made ? uint8_t(m.who.tribe | m.who.look << 2 | (m.who.gender ? 0x80 : 0)) : 0xFF);
    ::Memory::Write8(out + 0x1F, m.made ? uint8_t(m.who.trade) : 0xFF);
    if (!m.made) return;
    PutString(out + 7, m.who.name, 17);
    ::Memory::Write8(out + 0x19, 1); ::Memory::Write8(out + 0x1A, 1);
    int taste[8] = {1, 2, 3, 4, 5, 6, 7, 8};                // which food they like, in no particular order
    for (int i = 7; i > 0; --i) std::swap(taste[i], taste[std::rand() % (i + 1)]);
    for (int i = 0; i < 4; ++i) ::Memory::Write8(out + 0x1B + uint32_t(i), uint8_t(taste[i * 2] | taste[i * 2 + 1] << 4));
}
}
PPC_NATIVE_OVERRIDE_VOID(800cca58, online_wantcharacter, (uint32_t a0, uint32_t a1, uint32_t a2), (a0, a1, a2));     // InitCmakeInfo
PPC_NATIVE_OVERRIDE_VOID(800cbc4c, online_getcharacter, (uint32_t a0, uint32_t a1, uint32_t a2), (a0, a1, a2));      // GetCMakeInfo

namespace {
// Behind the names at the end of the game: grass and sky are rows of tiles, just long enough for 4:3; the clouds drift from
// one side to the other and start again.
bool StaffLayer(CpuContext* ctx, const char* name) {
    const bool cloud = std::strncmp(name, "a_cloud", 7) == 0;
    if (!cloud && std::strcmp(name, "a_gland") != 0 && std::strcmp(name, "a_sky") != 0 && std::strcmp(name, "a_sky2") != 0) return false;
    const int x = int32_t(ctx->gpr[6]), w = int32_t(ctx->gpr[8]), more = int(std::ceil(320 * (FfccWide::Factor() - 1)));
    if (w <= 0) return false;
    const CpuContext asked = *ctx;
    const auto draw = [&](int at) { *ctx = asked; ctx->gpr[6] = uint32_t(at); func_8006A764(ctx); };
    if (cloud) { draw(int(std::lround(320 + (x + w / 2.0 - 320) * (640 + w + 2 * more) / (640 + w) - w / 2.0))); return true; }
    draw(x);
    if (x <= 0 && x + w > 0) for (int at = x; at > -more;) draw(at -= w);                      // the one at the left edge
    if (x < 640 && x + w >= 640) for (int at = x + w; at < 640 + more; at += w) draw(at);        // the one at the right edge
    return true;
}
}

extern "C" void online_layer_8006a764(CpuContext* ctx) {
    char name[12] = {};
    for (uint32_t i = 0; i + 1 < sizeof(name); ++i) if ((name[i] = char(::Memory::Read8(ctx->gpr[5] + i))) == 0) break;
    if (std::strncmp(name, "playmode_bg", 11) == 0) {
        if (!ModeScreen()) {
            g_modeSince = g_frame;
            EndJourney();                // a journey given up during the opening
            RT_LOG(RT_TAG_OS) << "online: mode screen, script state " << ReadScript(2009) << " " << ReadScript(2010) << " " << ReadScript(2011) << std::endl;
        }
        g_modeSeen = g_frame;
    } else if (MenuOpen() && std::strncmp(name, "mode_", 5) == 0) {
        if (std::strcmp(name, "mode_m") == 0) DrawMenu(ctx);
        return;
    }
    if (FfccWide::Factor() != 1 && StaffLayer(ctx, name)) return;
    const uint32_t flags = ::Memory::Read32(ctx->gpr[1] + 16);
    const double wide = int32_t(ctx->gpr[8]) * ctx->fpr[1].d, left = int32_t(ctx->gpr[6]) - (flags & 1 ? wide / 2 : 0);      // 1: placed by its middle
    const bool bends = (flags >> 1 & 3) == 3, across = left <= 0 && left + wide >= 640;
    FfccWide::Screen whole(bends || across || std::strncmp(name, "playmode_bg", 11) == 0);       // what is behind it, or a backdrop
    func_8006A764(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8006A764, online_layer_8006a764, "online_layer_8006a764");

extern "C" void online_calcload_800fcfb4(CpuContext* ctx) {
    const uint32_t world = ::Memory::Read32(kWorldState);
    if (!g_travelling || ::Memory::Read16(world + 0x10) < 2) { func_800FCFB4(ctx); return; }
    if (g_loaded) return;
    LoadJourney(ctx);
    ShowParty(ctx);
    g_loaded = true;
    ::Memory::Write16(world + 0x1E, 1);      // m_nextMenuMode: done, on to the world map
    ::Memory::Write16(world + 0x18, 1);      // m_delay
}
REGISTER_NATIVE_FUNCTION_AS(0x800FCFB4, online_calcload_800fcfb4, "online_calcload_800fcfb4");

extern "C" void online_world_80100b00(CpuContext* ctx) {
    SetUpFamilies(ctx);
    func_80100B00(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80100B00, online_world_80100b00, "online_world_80100b00");

std::vector<Character> PartyMates() {                            // players 2 to 4 of this PC, as the game knows them
    std::vector<Character> out;
    for (uint32_t i = 1; i < 4; ++i) {
        const uint32_t slot = ::Memory::Read32(kPartySlots + i * 4), work = kCaravanWork + slot * 0xC30;
        if (slot >= 8 || !::Memory::Read32(work + 0x3A4)) continue;
        Character c;
        for (uint32_t n = 0; n < kNameBytes; ++n) if (const char l = char(::Memory::Read8(work + 0x3CA + n))) c.name += l; else break;
        c.name = PlainName(c.name);
        c.tribe = ::Memory::Read16(work + 0x3E0) & 3; c.gender = ::Memory::Read16(work + 0x3E2) & 1; c.look = ::Memory::Read16(work + 0x3E4) & 3;
        out.push_back(std::move(c));
    }
    return out;
}

// "Manage Friends" moves characters to other memory cards and deletes them; an online character lives in this PC's files.
extern "C" void online_wheel_800ed94c(CpuContext* ctx) {
    const uint32_t world = ::Memory::Read32(kWorldState);
    if (g_travelling && g_loaded && ::Memory::Read16(world + 0x1C) == 0 && ::Memory::Read16(world + 0x10) == 2 && ::Memory::Read16(world + 0x26) == 2) {
        bool pressed = false;
        for (const uint32_t pad : {0x80244140u + 4, 0x80244140u + 4 + 4 * 0x54}) {
            const uint16_t down = ::Memory::Read16(pad + 4);
            if (!(down & kA)) continue;
            ::Memory::Write16(pad + 4, uint16_t(down & ~kA));
            pressed = true;
        }
        if (pressed) {
            const CpuContext saved = *ctx;
            PlaySound(ctx, 4);
            *ctx = saved;
            Notice("Characters are managed in the caravan's camp while you play online.", 4);
        }
    }
    func_800ED94C(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800ED94C, online_wheel_800ed94c, "online_wheel_800ed94c");

// The page after "Set Out" asks who plays. The camp has asked that already, so the game goes on at once; whoever comes
// back to that page from the map can still change it.
extern "C" void online_page_800eeea0(CpuContext* ctx) {
    const uint32_t world = ::Memory::Read32(kWorldState), from = ::Memory::Read16(world + 0x1C), request = ::Memory::Read16(world + 0x20);
    const uint64_t menu = ctx->gpr[3];
    func_800EEEA0(ctx);
    if (!g_travelling || !g_loaded || !request) return;
    uint32_t page = ::Memory::Read16(world + 0x1C);
    static const bool ask = std::getenv("WIICOMPILED_ONLINE_ASK_PARTY") != nullptr;      // for tests: the game's own page
    if (!g_settled && !ask && from == 0 && page == 3) {
        int players = 0;
        for (uint32_t i = 0; i < 4; ++i) {                       // WmCharaSelectEntry: m_currentSlot, m_confirmed
            const uint32_t slot = ::Memory::Read32(kPartySlots + i * 4), entry = RosterEntry(i);
            const bool plays = slot < 8 && ::Memory::Read32(kCaravanWork + slot * 0xC30 + 0x3A4) != 0;
            if (plays) { ::Memory::Write16(entry + 4, uint16_t(slot)); ++players; }
            ::Memory::Write8(entry + 0xA, plays);
        }
        if (!players) return;
        ::Memory::Write16(world + 0x20, 1);                      // m_changeRequest: on
        ctx->gpr[3] = menu;
        func_800EEEA0(ctx);
        page = ::Memory::Read16(world + 0x1C);
        RT_LOG(RT_TAG_OS) << "online: " << players << " from the camp set out" << std::endl;
    }
    if (page != 4) return;
    g_settled = true;
    if (from == 3 || from == 0) CampPlayers(PartyMates());       // somebody else may play from here on
}
REGISTER_NATIVE_FUNCTION_AS(0x800EEEA0, online_page_800eeea0, "online_page_800eeea0");

extern "C" void online_drawload_800f7efc(CpuContext* ctx) {
    FfccWide::MenuView(true);
    func_800F7EFC(ctx);
    FfccWide::MenuView(false);
    if (g_travelling) { Painter p(ctx); p.Help("The caravan sets out..."); }
}
REGISTER_NATIVE_FUNCTION_AS(0x800F7EFC, online_drawload_800f7efc, "online_drawload_800f7efc");

extern "C" void online_makesave_800c369c(CpuContext* ctx) {
    func_800C369C(ctx);
    if (g_travelling && g_loaded) KeepProgress(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800C369C, online_makesave_800c369c, "online_makesave_800c369c");

extern "C" void online_gameover_8011C9C8(CpuContext* ctx) {
    func_8011C9C8(ctx);
    if (!FfccOnlineTravelling() || ::Memory::Read8(kGameWork + 0x13D2) == 0) return;
    // It is over when everyone is down. Nor for somebody who fell and is taken along by friends who have already gone ahead.
    const int stood = g_friendStood;
    if (stood == g_frame || (g_frame >= stood && g_frame - stood < 50) || MapGoing() || ShareFade() > 0) ::Memory::Write8(kGameWork + 0x13D2, 0);
}
REGISTER_NATIVE_FUNCTION_AS(0x8011C9C8, online_gameover_8011C9C8, "online_gameover_8011C9C8");

#endif // RECOMP_PROJECT_FFCC
