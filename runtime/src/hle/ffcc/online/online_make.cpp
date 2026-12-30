#include "online_make.h"

#include "../ffcc_rate.h"
#include "../ffcc_smooth.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "online_draw.h"
#include "online_menu.h"
#include "online_people.h"
#include "online_scale.h"
#include "runtime_log.h"

#include <chrono>
#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_800F6AB0(CpuContext* ctx);   // CMenuPcs::CallWorldParam
extern "C" void func_800F0A70(CpuContext* ctx);   // CMenuPcs::CalcCharaSelect: the world map's page "who plays"
extern "C" void func_800F2B00(CpuContext* ctx);   // CMenuPcs::CalcChara
extern "C" void func_800F98BC(CpuContext* ctx);   // CMenuPcs::DrawCMakeMenu
extern "C" void func_800EEB1C(CpuContext* ctx);   // CMenuPcs::ChgModel(place, tribe, look, gender)

namespace FfccOnline {
namespace MakeCode {

using Mem = ::Memory;

// PAL addresses and structures: FFCC-Decomp, src/cmake.cpp and include/ffcc/p_menu.h.
constexpr uint32_t kMenu = 0x802EA1C0u, kMode = kMenu + 0x740, kStateAt = kMenu + 0x82C, kWindowAt = kMenu + 0x848, kSlot = kMenu + 0x86A;
constexpr uint32_t kStateSize = 0x48, kWindowSize = 0xC, kInfo = 0x8030BB58u, kName = kInfo;
constexpr uint32_t kCalc = 0x80173BA4u, kDraw = 0x80173794u, kModel = 0x800EEB1Cu, kDrawInit = 0x80096148u, kLoadInit = 0x800A29DCu;
constexpr uint32_t kWorks = 0x8021EEC0u + 0x13F0, kWorkSize = 0xC30;
constexpr uint32_t kStepMode = 0x10, kStep = 0x16, kRow = 0x28, kSelect = 0x26;
constexpr uint32_t kHandles = kMenu + 0x774 + 0x20 * 4, kObjects = kMenu + 0x814, kObjectSize = 0x50, kModels = kMenu + 0x824, kModelSize = 0x34;       // CMenuPcs::m_wm: m_handles, m_worldObjData, m_charaModelData
constexpr int kNobody = 999, kLongest = 7, kNaming = 1, kGender = 2, kTribe = 3;      // the last three: steps

bool g_open = false, g_map = false;             // g_map: from the world map's page, which waits below
int g_slot = 0, g_spare = 0;                    // g_spare: a place nobody has, or -1
std::vector<std::pair<uint32_t, uint8_t>> g_before;     // what the page had where this screen works
std::array<int, 3> g_shown{-1, -1, -1};         // who stands there: tribe, look, gender
std::array<int, 3> g_coming{-1, -1, -1};        // who is loaded meanwhile, in a place nobody sees
bool g_loading = false;
std::array<int, 3> g_wish{-1, -1, -1};
int g_wishFor = 0;
uint16_t g_next = 0;                // a button to press in the next frame
std::array<uint8_t, kStateSize> g_state;        // the screen's own; the map's menus keep theirs in the same place
std::array<uint8_t, kWindowSize> g_window;

bool Valid(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u; }
template <size_t N> std::array<uint8_t, N> Swap(uint32_t at, const std::array<uint8_t, N>& with) {
    std::array<uint8_t, N> was;
    for (uint32_t i = 0; i < N; ++i) { was[i] = Mem::Read8(at + i); Mem::Write8(at + i, with[i]); }
    return was;
}
int Short(uint32_t at) { return int16_t(uint16_t(g_state[at] << 8 | g_state[at + 1])); }

// Names travel to other PCs and into files, where only plain letters are safe.
#if FFCC_JAPAN
// Kana as they are said, wide letters as plain ones: from Shift-JIS.
std::string Plain(const std::string& name) {
    static const char* const kana[86] = {
        "a", "a", "i", "i", "u", "u", "e", "e", "o", "o", "ka", "ga", "ki", "gi", "ku", "gu", "ke", "ge", "ko", "go", "sa", "za", "shi", "ji", "su", "zu",
        "se", "ze", "so", "zo", "ta", "da", "chi", "ji", "", "tsu", "zu", "te", "de", "to", "do", "na", "ni", "nu", "ne", "no", "ha", "ba", "pa", "hi",
        "bi", "pi", "fu", "bu", "pu", "he", "be", "pe", "ho", "bo", "po", "ma", "mi", "mu", "me", "mo", "ya", "ya", "yu", "yu", "yo", "yo", "ra", "ri",
        "ru", "re", "ro", "wa", "wa", "i", "e", "o", "n", "vu", "ka", "ke"};
    std::string out;
    bool twice = false;
    for (size_t i = 0; i < name.size(); ++i) {
        const uint32_t high = uint8_t(name[i]);
        if (high < 0x80) { if (high >= 32 && high < 127) out += char(high); continue; }
        if (++i >= name.size()) break;
        const uint32_t code = high << 8 | uint8_t(name[i]);
        if (code >= 0x824F && code <= 0x8258) out += char('0' + (code - 0x824F));
        else if (code >= 0x8260 && code <= 0x8279) out += char('A' + (code - 0x8260));
        else if (code >= 0x8281 && code <= 0x829A) out += char('a' + (code - 0x8281));
        const int n = code >= 0x829F && code <= 0x82F1 ? int(code - 0x829F) : code >= 0x8340 && code <= 0x8396 && code != 0x837F ? int(code - 0x8340 - (code > 0x837F)) : -1;
        if (n < 0) continue;
        if (n == 34) { twice = true; continue; }                                  // the small tsu: the next one begins twice
        std::string sound = kana[n];
        const bool small = n < 10 ? n % 2 == 0 : n == 66 || n == 68 || n == 70;     // together with the one before it
        if (small && out.size() > 1 && std::strchr("iueo", out.back())) {
            out.pop_back();
            if (n > 10 && (std::tolower(out.back()) == 'j' || (out.back() == 'h' && out.size() > 1 && std::strchr("sc", std::tolower(out[out.size() - 2]))))) sound.erase(0, 1);
        }
        if (twice && !std::strchr("aiueo", sound[0])) sound.insert(0, 1, sound[0]);
        twice = false;
        if (out.empty()) sound[0] = char(std::toupper(sound[0]));
        out += sound;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(0, 1);
    out.resize(std::min(out.size(), size_t(kLongest)));
    return out.empty() ? std::string("Mog") : out;
}
#else
std::string Plain(const std::string& name) {
    static const char* const upper = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPs", *const lower = "aaaaaaaceeeeiiiidnooooo/ouuuuypy";
    std::string out;
    for (const char c : name) {
        const uint8_t u = uint8_t(c);
        out += u < 127 && u >= 32 ? c : u >= 0xE0 ? lower[u - 0xE0] : u >= 0xC0 ? upper[u - 0xC0] : u == 0x8C ? 'O' : u == 0x9C ? 'o' : u == 0xA1 ? '!' : u == 0xBF ? '?' : '\'';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(0, 1);
    return out;
}
#endif

void Open(CpuContext* ctx, const MakeOrder& order) {
    g_open = true; g_slot = order.slot; g_next = 0;
    g_state.fill(0); g_window.fill(0);
    g_shown = g_wish = {-1, -1, -1};
    g_loading = false;
    g_map = order.map; g_before.clear();
    RT_LOG(RT_TAG_OS) << "online: the game's own creation, place " << g_slot << (g_map ? " on the map" : "") << std::endl;
    g_spare = g_slot ? 0 : 1;
    if (g_map) {
        g_spare = -1;
        for (int i = 0; i < 8; ++i) if (i != g_slot && Mem::Read32(kWorks + uint32_t(i) * kWorkSize + 0x3A4) == 0) g_spare = i;
        const auto keep = [](uint32_t at, uint32_t size) { for (uint32_t i = 0; i < size; ++i) g_before.emplace_back(at + i, Mem::Read8(at + i)); };
        keep(kWorks + uint32_t(g_slot) * kWorkSize, kWorkSize);
        for (const uint32_t object : {22u, 32u + uint32_t(g_slot)}) keep(Mem::Read32(kObjects) + object * kObjectSize, kObjectSize);
        return;
    }
    for (uint32_t i = 0; i < 8; ++i) GameCall(ctx, kLoadInit, kWorks + i * kWorkSize);     // setting out writes them anew
    for (uint32_t i = 0; i < 8; ++i) Mem::Write32(kWorks + i * kWorkSize + 0x3A4, 0);
    for (const Character& c : order.others) MakeCharacter(ctx, c, uint32_t(c.slot));       // nobody twice in one caravan
}
void Close(CpuContext* ctx, bool stay = false) {       // stay: the character that was made, for the map's page
    g_open = false;
    TypeName(false);
    for (const auto& [at, value] : g_before) Mem::Write8(at, value);        // the page puts the character in itself
    g_before.clear();
    if (stay) Mem::Write8(Mem::Read32(kModels) + uint32_t(g_slot) * kModelSize + 0xC, 1);
    for (const int place : {stay ? -1 : g_slot, g_spare}) if (place >= 0) GameCall(ctx, kModel, kMenu, uint32_t(place), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);     // ChgModel: nobody stands there
}

bool WideCut(const std::string& name) {          // whether it ends in half a wide letter
#if FFCC_JAPAN
    size_t i = 0;
    while (i < name.size()) i += uint8_t(name[i]) >= 0x80 ? 2 : 1;
    return i > name.size();
#else
    return false;
#endif
}
void Keys(uint16_t& press) {
    const bool naming = Short(kStep) == kNaming && Short(kStepMode) == 1;
    TypeName(naming);
    if (!naming) return;
    std::string name;
    for (uint32_t i = 0; i < kNameBytes; ++i) if (const char c = char(Mem::Read8(kName + i))) name += c; else break;
    const std::string before = name;
    for (const auto& [code, letter] : TakeKeys()) {
        if (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER) { press = kStart; g_next = kA; }      // to "OK", and press it
        else if (code == SDL_SCANCODE_ESCAPE) { if (name.empty()) press = kB; else name.clear(); }
        else if (code == SDL_SCANCODE_BACKSPACE) { if (!name.empty()) name.pop_back(); if (WideCut(name)) name.pop_back(); }
        else if (letter >= 32 && letter < 127 && name.size() < size_t(kLongest)) name += char(letter);
    }
    if (name != before) for (uint32_t i = 0; i <= uint32_t(kLongest); ++i) Mem::Write8(kName + i, i < name.size() ? uint8_t(name[i]) : 0);
}

// The game shows the character once it is chosen. Here it is there while somebody looks through them. The game's window
// is not drawn as long as nobody is loaded, so the next one is loaded in another place, and then they change places.
void Bring(CpuContext* ctx, const std::array<int, 3>& who) {
    if (g_spare < 0) {                          // a full caravan: straight to its place
        g_shown = who; g_loading = false;
        ctx->gpr[3] = kMenu; ctx->gpr[4] = uint32_t(g_slot); ctx->gpr[5] = uint32_t(who[0]); ctx->gpr[6] = uint32_t(who[1]); ctx->gpr[7] = uint32_t(who[2]);
        func_800EEB1C(ctx);
        return;
    }
    g_coming = who; g_loading = true;
    GameCall(ctx, kModel, kMenu, uint32_t(g_spare), uint32_t(who[0]), uint32_t(who[1]), uint32_t(who[2]));
}
// As CCharaPcs::CHandle::IsModelLoaded, which the Japanese version has no copy of.
bool Loaded(uint32_t handle) {
    const uint32_t step = Mem::Read32(handle + 0x188), model = Mem::Read32(handle + 0x168);
    return (step == 0 || step == 7) && model != 0 && Mem::Read32(model + 0xB0) != 0;
}
void Arrive(CpuContext* ctx) {
    if (!g_loading) return;
    const uint32_t here = kHandles + uint32_t(g_slot) * 4, there = kHandles + uint32_t(g_spare) * 4;
    if (!Loaded(Mem::Read32(there))) return;
    const uint32_t old = Mem::Read32(here), models = Mem::Read32(kModels);
    Mem::Write32(here, Mem::Read32(there)); Mem::Write32(there, old);
    Mem::Write8(models + uint32_t(g_slot) * kModelSize + 0xC, g_coming[0] >= 0);       // m_modelChanged: it gets its movements
    Mem::Write8(models + uint32_t(g_spare) * kModelSize + 0xC, 0);
    g_shown = g_coming; g_loading = false;
}
void Preview(CpuContext* ctx) {
    const int step = Short(kStep);
    const std::array<int, 3> last = g_loading ? g_coming : g_shown;
    std::array<int, 3> wish = last;
    if (step == kGender) wish = {-1, -1, -1};
    if (step == kTribe && Short(kStepMode) == 1) wish = {Short(kSelect) & 3, Short(kRow) & 3, Mem::Read8(kInfo + 0x12) & 1};
    if (wish != g_wish) { g_wish = wish; g_wishFor = 0; }
    if (wish == last || ++g_wishFor < 4) return;                     // not for every one on the way
    Bring(ctx, wish);
}

// The world map's page "who plays": whoever wants to come along needs a place in the caravan first. Their press of A waits
// until the server has answered.
int g_places = 1, g_asker = -1, g_asked = 0, g_renew = 0;
Pending g_answer;
void MapPlaces() {
    const View v = Look();
    if (!v.joined && !v.away) { g_asker = -1; g_answer.reset(); return; }
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last > std::chrono::seconds(1)) { g_places = 1; g_asker = -1; }       // the page has just opened
    last = now;
    const uint32_t entries = Mem::Read32(kMenu + 0x828);
    int count = 1, choosing = 0;
    bool wants[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t entry = entries + i * 0x10;                   // WmCharaSelectEntry: 0xA confirmed, 0xB makes a character, 0xD connected
        if (!i) continue;                                            // player 1's place is taken from the start
        const bool in = Mem::Read8(entry + 0xA) || Mem::Read8(entry + 0xB);
        if (Mem::Read8(entry + 0xB) && !choosing) choosing = int(i);
        count += in;
        wants[i] = !in && Mem::Read8(entry + 0xD) && (Mem::Read16(0x80244140u + 4 + i * 0x54 + 4) & kA);
    }
    Choosing(choosing);
    const int here = LocalPlayers();
    if (g_answer) {
        const Result r = Poll(g_answer);
        if (r.state != Result::Waiting) {
            g_answer.reset();
            if (g_asker >= 0) RT_LOG(RT_TAG_OS) << "online: asked for " << g_asked << " places on the map (player " << g_asker + 1 << "): " << (r.state == Result::Done ? "yes" : r.error) << std::endl;
            if (r.state == Result::Done) g_places = g_asked;
            else ShowNotice(r.error, 4);
            if (r.state == Result::Done && g_asker >= 0) Mem::Write16(0x80244140u + 4 + uint32_t(g_asker) * 0x54 + 4, uint16_t(Mem::Read16(0x80244140u + 4 + uint32_t(g_asker) * 0x54 + 4) | kA));
            if (g_asker >= 0) wants[g_asker] = false;
            g_asker = -1;
            g_renew = 0;
        }
    }
    int room = std::max(g_places, here) - count;
    for (uint32_t i = 1; i < 4; ++i) {
        if (!wants[i]) continue;
        if (!g_answer && room > 0) { --room; continue; }
        const uint32_t pressed = 0x80244140u + 4 + i * 0x54 + 4;
        Mem::Write16(pressed, uint16_t(Mem::Read16(pressed) & ~kA));
        if (g_answer) continue;
        g_asker = int(i); g_asked = count + 1;
        g_answer = AskPlaces(g_asked);
    }
    // The server keeps it for a moment only, and hears when somebody steps back.
    if (!g_answer && ++g_renew > 100 && (count > here || g_places > here)) { g_renew = 0; g_asked = std::max(count, here); g_answer = AskPlaces(g_asked); }
}

} // namespace MakeCode

std::string PlainName(const std::string& name) { return MakeCode::Plain(name); }

void MakeFrame(CpuContext* ctx) {
    using namespace MakeCode;
    const bool between = FfccSmooth::Drawing();
    const MakeOrder order = MakeWanted();
    if (!g_open && (!order.wanted || between)) return;
    const uint32_t state = Mem::Read32(kStateAt), window = Mem::Read32(kWindowAt);
    if (!Valid(state) || !Valid(window) || Mem::Read32(kMode) != 1) { if (g_open) { g_open = false; TypeName(false); if (order.wanted) MakeDone(nullptr); } return; }
    if (!order.wanted) { if (!between) Close(ctx); return; }
    if (!g_open) { TakeMakeButtons(); TakeKeys(); Open(ctx, order); }

    uint16_t press = 0;
    if (!between) { press = uint16_t(TakeMakeButtons() | std::exchange(g_next, uint16_t(0))); Keys(press); }
    const auto stateBefore = Swap(state, g_state);
    const auto windowBefore = Swap(window, g_window);
    const uint16_t slotBefore = Mem::Read16(kSlot);
    Mem::Write16(kSlot, uint16_t(g_slot));
    if (!between) {
        Arrive(ctx);
        PressPads(press);
        GameCall(ctx, kCalc, kMenu);
        PressPads(0);
    }
    {   // below the game's own "Confirm" and "Yes / No"
        Painter p(ctx);
        const std::string who = "Player " + std::to_string(order.player + 1);
        const int step = Short(kStep);
        if (step == kNaming) p.Help(who + ": Type, or A: Choose   B: Erase   START: Done", true);
        else p.Help(who + "   A: Choose   B: Back", step >= 5);
    }
    GameCall(ctx, kDrawInit, kMenu);          // the font leaves its own drawing state behind
    GameCall(ctx, kDraw, kMenu);
    const bool over = Mem::Read16(kSlot) == kNobody;
    Mem::Write16(kSlot, slotBefore);
    const auto stateNow = Swap(state, stateBefore);
    const auto windowNow = Swap(window, windowBefore);
    if (between) return;
    g_state = stateNow; g_window = windowNow;
    if (!over) Preview(ctx);
    if (!over) return;
    const uint32_t work = kWorks + uint32_t(g_slot) * kWorkSize;
    const bool made = Mem::Read32(work + 0x3A4) != 0;
    Character c;
    if (made) {
        std::string name;
        for (uint32_t i = 0; i < kNameBytes; ++i) if (const char l = char(Mem::Read8(work + 0x3CA + i))) name += l; else break;
        c.name = Plain(name); c.slot = g_slot;
        c.trade = int(Mem::Read32(work + 0x3AC)) & 7; c.tribe = Mem::Read16(work + 0x3E0) & 3; c.gender = Mem::Read16(work + 0x3E2) & 1; c.look = Mem::Read16(work + 0x3E4) & 3;
        RT_LOG(RT_TAG_OS) << "online: made " << c.name << ", tribe " << c.tribe << " gender " << c.gender << " look " << c.look << " family " << c.trade << std::endl;
    }
    Close(ctx, made && g_map);
    MakeDone(made ? &c : nullptr);
}

} // namespace FfccOnline

using namespace FfccOnline;

// The world's scripts hear of a new family when the caravan sets out, not in camp.
extern "C" void online_family_800f6ab0(CpuContext* ctx) { if (!MakeCode::g_open) func_800F6AB0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800F6AB0, online_family_800f6ab0, "online_family_800f6ab0");

extern "C" void online_model_800eeb1c(CpuContext* ctx) {
    using namespace MakeCode;
    if (g_open && int(ctx->gpr[4]) == g_slot) {
        std::array<int, 3> who{int(ctx->gpr[5]), int(ctx->gpr[6]), int(ctx->gpr[7])};
        if (who[0] < 0) who = {-1, -1, -1};
        if (who != (g_loading ? g_coming : g_shown)) { const CpuContext saved = *ctx; Bring(ctx, who); *ctx = saved; }
        return;
    }
    func_800EEB1C(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800EEB1C, online_model_800eeb1c, "online_model_800eeb1c");

// The page "who plays" stands still and unseen meanwhile.
extern "C" void online_choose_800f0a70(CpuContext* ctx) { if (!FfccSmooth::Drawing()) MakeCode::MapPlaces(); if (!(MakeCode::g_open && MakeCode::g_map)) func_800F0A70(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800F0A70, online_choose_800f0a70, "online_choose_800f0a70");
extern "C" void online_stand_800f2b00(CpuContext* ctx) { if (!(MakeCode::g_open && MakeCode::g_map)) func_800F2B00(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800F2B00, online_stand_800f2b00, "online_stand_800f2b00");
extern "C" void online_page_800f98bc(CpuContext* ctx) { if (!(MakeCode::g_open && MakeCode::g_map)) func_800F98BC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800F98BC, online_page_800f98bc, "online_page_800f98bc");

#endif // RECOMP_PROJECT_FFCC
