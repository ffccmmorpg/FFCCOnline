// Smooth motion: more pictures than game frames, while the game itself keeps its 25 frames a second (30 in the American version).
//
// Rules, scripts, enemies and hits count frames, so they stay exactly as they are. Once a game frame has been worked
// out, its movement is played out over the time it lasts: before each picture in between, everything that moves is
// taken to where it is at that moment, the game's own drawing functions run, and memory is put back as it was. The last
// picture of a game frame is the original one, shown when the original showed it, and the game never notices the others.
#include "guest_flat_memory.h"
#include "ffcc_smooth.h"
#include "ffcc_rate.h"
#include "ffcc_wide.h"
#include "ffcc_menus.h"
#include "ffcc_stats.h"
#include "online/online_looks.h"
#include "online/online_people.h"
#include "hle_stubs.h"
#include "abi_bridge.h"
#include "gx_guest_write.h"
#include "memory.h"
#include "runtime_config.h"
#include "runtime_log.h"
#include "settings_overlay.h"
#include "../audio/ax_dsp.h"
#include "../gx/gx_internal.h"

#include <aurora/aurora.h>
#include <dolphin/gx.h>

#include <SDL3/SDL.h>
#include <aurora/gfx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" int32_t OS__DisableInterrupts_801a65ac();
extern "C" int32_t OS__RestoreInterrupts_801a65d4(int32_t level);
void VI_HLE_PresentAt(uint64_t nanos);
void VI_HLE_ProcessRetracesDeferred(int maxToProcess);
std::chrono::steady_clock::time_point VI_HLE_LastRetrace();
void EnsureAuroraFrameActive();

extern "C" void GX__SetVtxDesc_8016d3a4(uint32_t attr, uint32_t type);
extern "C" void GX__SetVtxAttrFmt_8016dc68(uint32_t format, uint32_t attr, uint32_t count, uint32_t type, uint32_t fraction);
extern "C" void SelectThread_801a9c08(CpuContext* ctx);
extern "C" void func_80047528(CpuContext* ctx);   // CGraphicPcs::drawFlip
extern "C" void func_80102FB4(CpuContext* ctx);   // _InitGxFunc
extern "C" void func_80045178(CpuContext* ctx);   // CGraphicPcs::drawScreenFade
extern "C" void func_80071B64(CpuContext* ctx);   // CChara::CModel::calcMatrix
extern "C" void func_80071078(CpuContext* ctx);   // CChara::CModel::dynamics
extern "C" void func_80074598(CpuContext* ctx);   // CCharaPcs::CHandle::draw
extern "C" void func_800722F4(CpuContext* ctx);   // CChara::CModel::CalcSkin
extern "C" void func_8002E1C0(CpuContext* ctx);   // COctTree::SetDrawFlag
extern "C" void func_80028FD8(CpuContext* ctx);   // CMapObj::SetDrawFlag

namespace SmoothImpl {      // named: the FFCC sources are compiled as one
using Clock = std::chrono::steady_clock;
constexpr uint32_t kRam = 0x80000000u, kRamSize = 0x01800000u;
constexpr uint32_t kSystem = 0x80244340u, kGraphic = 0x80230E48u, kGamePaused = 0x8021EEC0u + 0x8 + 0x13D4;
constexpr double kTick = 1.0 / kGameRate;

bool g_drawing = false, g_known = false;
int g_picture = 0;
bool g_enabled = RuntimeConfigFile::DynamicFramerate();
bool g_measureAnew = true;                            // what was known of the time pictures take is out of date
uint32_t g_tick = 0;                                  // game frames so far
// The menus and friends of the port live in memory the GameCube does not have; only what they use of it is kept.
constexpr uint32_t kHigh = 0x91000000u, kHighSize = 0x06000000u, kChunk = 0x20000u;
struct Snapshot {
    uint8_t* p = nullptr;
    uint8_t& operator[](size_t i) const { return p[i]; }
};
Snapshot g_now, g_before;                             // memory after this game frame's work, and after the one before
size_t At(uint32_t a) { return a < kHigh ? a - kRam : a - kHigh + kRamSize; }
std::vector<uint32_t> g_chunks;                       // where the pieces are that are kept
uint32_t g_kept[kHighSize / kChunk] = {};             // the last game frame each piece of the high memory was kept in
bool InHigh(uint32_t a, uint32_t size) {
    if (a < kHigh || a >= kHigh + kHighSize - size) return false;
    return g_kept[(a - kHigh) / kChunk] == g_tick && g_kept[(a + size - 1 - kHigh) / kChunk] == g_tick;
}

uint32_t R32(uint32_t a) { return ::Memory::Read32(a); }

int FixedPictures() {                                 // WIICOMPILED_SMOOTH=<n>: always n pictures per game frame; 1: off
    static const int n = [] { const char* e = std::getenv("WIICOMPILED_SMOOTH"); return e ? std::atoi(e) : 0; }();
    return n;
}

// Several threads: comparing all of the game's memory twice per picture is most of the cost on one.
class Helpers {
public:
    Helpers() { for (int i = 1; i < kThreads; ++i) std::thread([this] { Work(); }).detach(); }
    template <class F> void Run(uint32_t parts, F&& f) {
        job_ = [&f](uint32_t part) { f(part); };
        parts_ = parts; next_ = 0; left_ = kThreads - 1;
        round_.fetch_add(1); round_.notify_all();
        Take();
        for (int now = left_; now != 0; now = left_) left_.wait(now);
    }
private:
    static constexpr int kThreads = 7;
    void Take() { for (uint32_t part = next_++; part < parts_; part = next_++) job_(part); }
    void Work() {
        for (uint32_t seen = 0;;) {
            round_.wait(seen); seen = round_;
            Take();
            if (--left_ == 0) left_.notify_all();
        }
    }
    std::function<void(uint32_t)> job_;
    std::atomic<uint32_t> round_{0}, next_{0};
    std::atomic<int> left_{0};
    uint32_t parts_ = 0;
};
Helpers& Help() { static Helpers* const h = new Helpers; return *h; }

// Makes one side the same as the other, memory or the snapshot, and calls changed(address, size) for every piece that was not.
// Most of the memory is models, pictures and sound that never change: a piece that has been the same for a few seconds is
// made still, and then needs neither looking at nor putting back. The first write to it wakes it (guest_flat_memory.h);
// both snapshots hold what was there before.
constexpr uint32_t kStillAfter = 75;
std::vector<uint32_t> g_pieceMoved(At(kHigh + kHighSize) / kChunk, 0);     // when it last changed
std::vector<uint8_t> g_pieceStill(kRamSize / kChunk, 0);
static_assert(kChunk == GuestFlat::kStillPiece);
template <class F> size_t Copy(bool toMemory, F&& changed) {
    constexpr size_t kPage = 4096, kLine = 64;
    static std::vector<std::vector<uint32_t>> found;
    if (found.size() < g_chunks.size()) found.resize(g_chunks.size());
    Help().Run(uint32_t(g_chunks.size()), [&](uint32_t part) {
        found[part].clear();
        const uint32_t at = g_chunks[part];
        if (GuestFlat::IsStill(at)) return;
        uint8_t* const live = ::Memory::GetPointer(at, kChunk); uint8_t* const kept = &g_now[At(at)];
        uint8_t* const to = toMemory ? live : kept; const uint8_t* const from = toMemory ? kept : live;
        for (size_t p = 0; p < kChunk; p += kPage) {
            if (std::memcmp(to + p, from + p, kPage) == 0) continue;
            for (size_t l = p; l < p + kPage; l += kLine) {
                if (std::memcmp(to + l, from + l, kLine) == 0) continue;
                std::memcpy(to + l, from + l, kLine);
                found[part].push_back(at + uint32_t(l));
            }
        }
    });
    size_t lines = 0;
    for (size_t part = 0; part < g_chunks.size(); ++part) {
        if (!found[part].empty()) g_pieceMoved[At(g_chunks[part]) / kChunk] = g_tick;
        for (const uint32_t at : found[part]) { changed(at, kLine); ++lines; }
    }
    return lines;
}

// Once per game frame, when both snapshots were just made.
void MakeStill() {
    static const char* const set = std::getenv("WIICOMPILED_SMOOTH_STILL");      // 0: never, to compare
    static const bool never = set && *set == '0';
    int left = never ? 0 : 6;                                                   // a few at a time
    for (uint32_t c = 0; c < kRamSize / kChunk; ++c) {
        const uint32_t at = kRam + c * kChunk;
        if (GuestFlat::IsStill(at)) continue;
        if (g_pieceStill[c]) { g_pieceStill[c] = 0; g_pieceMoved[c] = g_tick; continue; }   // somebody woke it
        if (left == 0 || g_tick - g_pieceMoved[c] <= kStillAfter) continue;
        --left;
        if (!GuestFlat::MakeStill(at)) { g_pieceMoved[c] = g_tick; continue; }
        g_pieceStill[c] = 1;
        // Another thread may have written just before.
        const uint8_t* const live = ::Memory::GetPointer(at, kChunk);
        if (std::memcmp(live, &g_now[At(at)], kChunk) != 0 || std::memcmp(live, &g_before[At(at)], kChunk) != 0) GuestFlat::Wake(at, kChunk);
    }
}

// Once per game frame: what to keep.
void ChooseChunks() {
    g_chunks.clear();
    for (uint32_t at = 0; at < kRamSize; at += kChunk) g_chunks.push_back(kRam + at);
    FfccSmooth::Regions used;
    FfccMenus::Memory(used);
    FfccOnline::PeopleMemory(used);
    std::vector<uint32_t> fresh;
    for (const auto& [from, size] : used) {
        if (size == 0 || from < kHigh || from + size > kHigh + kHighSize) continue;
        for (uint32_t c = (from - kHigh) / kChunk; c <= (from + size - 1 - kHigh) / kChunk; ++c) {
            if (g_kept[c] == g_tick) continue;
            if (g_kept[c] + 1 != g_tick) fresh.push_back(c);
            g_kept[c] = g_tick;
            g_chunks.push_back(kHigh + c * kChunk);
        }
    }
    // Not kept a game frame ago: as if nothing in it had moved.
    for (const uint32_t c : fresh) g_pieceMoved[At(kHigh + c * kChunk) / kChunk] = g_tick;
    for (const uint32_t c : fresh) std::memcpy(&g_before[At(kHigh + c * kChunk)], ::Memory::GetPointer(kHigh + c * kChunk, kChunk), kChunk);
}

double Since(Clock::time_point& t) { const auto n = Clock::now(); const double d = std::chrono::duration<double, std::milli>(n - t).count(); t = n; return d; }
void CallDrawing(CpuContext* ctx) {
    const uint32_t sentinel = kSystem + 8;
    const bool paused = ::Memory::Read8(kGamePaused) != 0, still = R32(kSystem + 0x1254) != 0;
    for (uint32_t order = R32(sentinel + 0x14); order != sentinel && order != 0; order = R32(order + 0x14)) {
        const uint32_t priority = R32(order), entry = R32(order + 0x20);
        if (priority < 0x28 || priority > 0x4B) continue;
        const uint32_t flags = R32(entry + 0x10);              // as in CSystem::ExecScenegraph
        if (paused ? !(flags & 0x18) : (flags & 0x10) || (still && !(flags & 5))) continue;
        uint32_t self = R32(order + 0x18) + R32(entry), target = R32(entry + 8);
        if (const int32_t slot = int32_t(R32(entry + 4)); slot >= 0) target = R32(R32(self + target) + uint32_t(slot));
        ctx->gpr[3] = self;
        InvokeIndirectCpu(target, ctx);
    }
}
} // namespace SmoothImpl

#include "ffcc_smooth_state.inl"

namespace FfccSmooth {
using namespace SmoothImpl;
bool Drawing() { return g_drawing; }
int Picture() { return g_picture; }
float Part() { return g_part; }
std::pair<uint32_t, uint32_t> StageUsed(uint32_t stage) {
    const uint32_t start = R32(stage + 8), end = R32(stage + 0xC);
    uint32_t used = start + 0x80;
    int guard = 0;
    for (uint32_t b = R32(R32(stage + 0x110) + 8); b > start && b < end && ::Memory::Read16(b) == 0x4B41 && ++guard < 100000;) {
        const uint32_t next = R32(b + 8);
        if (::Memory::Read8(b + 2) & 4) used = std::max(used, std::min(next, end));
        b = next;
    }
    return {start, used - start};
}
uint32_t Tick() { return g_tick; }
void Reset() { g_known = false; g_poses.clear(); }
bool Enabled() { return FixedPictures() ? FixedPictures() > 1 : g_enabled; }
bool Cut() { return g_cut; }
void SetEnabled(bool on) { g_enabled = on; g_known = false; g_measureAnew = true; }
}

namespace SmoothImpl {
struct Times { double keep = 0, move = 0, draw = 0, show = 0, back = 0; int n = 0; size_t pages = 0; } g_times;

void DrawBetween(CpuContext* ctx, double part, Clock::time_point showAt, bool check = false) {
    Clock::time_point t = Clock::now();
    const int32_t interrupts = OS__DisableInterrupts_801a65ac();
    AxDspHle::JoinMixWorker();
    Copy(false, [](uint32_t, size_t) {});
    const auto menus = FfccMenus::Keep();
    const auto registers = std::make_unique<CpuContext>(*ctx);
    g_times.keep += Since(t);
    g_drawing = true;
    MoveEverything(ctx, float(part));
    g_times.move += Since(t);
    if (check) CheckArrival(); else {
    CallDrawing(ctx);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    EnsureAuroraFrameActive();
    GXDrawDone();
    g_times.draw += Since(t);
    GXCopyDisp(::Memory::GetPointer(R32(kGraphic + 0x71E4)), GX_TRUE);
    aurora_wait_for_frame_worker();
    settings_overlay::Draw();
    VI_HLE_PresentAt(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(showAt.time_since_epoch()).count()));
    }
    g_times.show += Since(t);
    g_times.pages += Copy(true, [](uint32_t at, size_t size) { GxGuestWrite::NotifyWrite(at, uint32_t(size)); });
    FfccMenus::PutBack(menus);
    *ctx = *registers;
    g_drawing = false;
    func_80102FB4(ctx);
    *ctx = *registers;
    OS__RestoreInterrupts_801a65d4(interrupts);
    g_times.back += Since(t);
    if (++g_times.n % 200 == 0 && FfccStats::Enabled()) {
        RT_LOGF(RT_TAG_GX, "smooth: keep %.2f move %.2f draw %.2f show %.2f back %.2f ms, %zu lines\n", g_times.keep / 200, g_times.move / 200, g_times.draw / 200,
                g_times.show / 200, g_times.back / 200, g_times.pages / 200);
        g_times = Times();
    }
}

// ---- the game's own picture when only ours are shown
// Its drawing still has to run, because it counts fades and menus on. But the scenery and the characters are most of the
// work, change nothing in the game, and are left out. Some effects keep a copy of the picture for later: for the trail of the
// motion blur and for a wanted copy of the screen everything is drawn. For copies nobody could foresee the picture is drawn
// once more, whole; those that our pictures make for themselves all the time do not count.
bool g_unseen = false;                                // our pictures were shown and this one will not be
int g_leftOut = 0;                                    // 0: not decided yet, 1: yes, -1: no
bool g_again = false;
struct ScreenCopy { uint32_t to, place, size, tick; bool again; int ticks; };      // ticks: in how many game frames in a row
std::vector<ScreenCopy> g_copies;

bool LeftOut() {
    if (!g_unseen || g_drawing) return false;
    if (g_leftOut == 0) {
        constexpr uint32_t kGraphicPcs = 0x80268E90u, kWanted = 0xBC, kBlurMode = 0xE4, kBlurFades = 0xE8, kBlurs = 0x7358;
        // The coloured filter of the opening copies the screen between its own four quarters: drawn again there, the rest of
        // its shapes would no longer fit the vertex format.
        constexpr uint32_t kFilter = kGraphicPcs + 4 + 0x2C;
        const bool filter = (R32(kFilter) || R32(kFilter + 0x10)) && R32(kFilter + 0x14) == 4;
        g_leftOut = filter || R32(kGraphicPcs + kWanted) || R32(kGraphicPcs + kBlurMode) || R32(kGraphicPcs + kBlurFades) || R32(kGraphic + kBlurs) ? -1 : 1;
    }
    return g_leftOut > 0;
}

// How the corners of shapes are laid out. An effect sets that up before it wants its copy and goes on drawing afterwards: read
// with the layout that the characters left behind, its lists make no sense, and the game stopped.
struct Layout {
    HleGxState::VtxArray arrays[26];
    GXAttrType types[26];
    VtxAttrFmt formats[8][26];
    Layout() {
        std::memcpy(arrays, g_hleGxState.vtxArray, sizeof(arrays));
        std::memcpy(types, g_hleGxState.vtxDesc, sizeof(types));
        std::memcpy(formats, g_hleGxState.vtxAttrFmt, sizeof(formats));
    }
    void PutBack() const {
        std::memcpy(g_hleGxState.vtxArray, arrays, sizeof(arrays));
        for (uint32_t a = GX_VA_PNMTXIDX; a <= GX_VA_TEX7; ++a) GX__SetVtxDesc_8016d3a4(a, types[a]);
        for (uint32_t f = 0; f < 8; ++f)
            for (uint32_t a = GX_VA_POS; a <= GX_VA_TEX7; ++a) GX__SetVtxAttrFmt_8016dc68(f, a, formats[f][a].cnt, formats[f][a].type, formats[f][a].frac);
    }
};

void DrawAgain(CpuContext* ctx) {
    const Layout layout;
    FfccWide::Middle middle;                          // an effect in the middle of its work wanted the copy
    const int32_t interrupts = OS__DisableInterrupts_801a65ac();
    AxDspHle::JoinMixWorker();
    Copy(false, [](uint32_t, size_t) {});
    const auto menus = FfccMenus::Keep();
    const auto registers = std::make_unique<CpuContext>(*ctx);
    g_drawing = g_again = true;
    g_part = 1;
    GXSetColorUpdate(GX_TRUE);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    EnsureAuroraFrameActive();
    GXDrawDone();
    GXCopyDisp(::Memory::GetPointer(R32(kGraphic + 0x71E4)), GX_TRUE);      // an empty screen
    CallDrawing(ctx);
    Copy(true, [](uint32_t at, size_t size) { GxGuestWrite::NotifyWrite(at, uint32_t(size)); });
    FfccMenus::PutBack(menus);
    *ctx = *registers;
    g_drawing = g_again = false;
    layout.PutBack();
    func_80102FB4(ctx);
    *ctx = *registers;
    OS__RestoreInterrupts_801a65d4(interrupts);
}

// ---- when to show what
double g_refresh = 0;                                 // of the screen the window is on
Clock::time_point g_next{};                           // the next picture of our own is for this moment
Clock::time_point g_left{};                           // when the game went on
bool g_instead = false;                               // our pictures were shown and the game's own is not needed
int g_dropped = 0;
constexpr double kOurs = 6, kGames = 8;               // ms, until measured
double g_ours = kOurs, g_games = kGames;              // one picture of ours; the game's own work in a game frame
int g_share = 1;                                      // every how manieth picture of the screen is a new one
uint32_t g_slower = 0;                                // when that last changed
int g_tight = 0, g_easy = 0;                          // for how many game frames there has been too little time, or enough for more
uint32_t g_drew = 0;                                  // when there last was a picture of ours

// To try other screens and slow moments: WIICOMPILED_SMOOTH_SCREEN=<Hz>; WIICOMPILED_SMOOTH_SLOW=<ms>,<from>,<to>,<game>:
// each picture of ours takes that much longer between those game frames, and the game itself <game> ms longer always.
struct Slow {
    unsigned ms = 0, from = 0, to = 0, game = 0;
    Slow() { if (const char* e = std::getenv("WIICOMPILED_SMOOTH_SLOW")) std::sscanf(e, "%u,%u,%u,%u", &ms, &from, &to, &game); }
} g_slow;
double ScreenRefresh() {
    static const char* const as = std::getenv("WIICOMPILED_SMOOTH_SCREEN");
    if (as) return std::clamp(std::atof(as), double(kGameRate), 240.0);
    static uint32_t checked = 0;
    if (g_refresh == 0 || g_tick - checked > 50) {
        checked = g_tick;
        g_refresh = 60;
        int n = 0;
        if (SDL_Window** const windows = SDL_GetWindows(&n)) {
            const SDL_DisplayID display = n > 0 ? SDL_GetDisplayForWindow(windows[0]) : 0;
            if (const SDL_DisplayMode* const mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr; mode && mode->refresh_rate > 1) g_refresh = mode->refresh_rate;
            SDL_free(windows);
        }
    }
    return std::min(g_refresh, 240.0);
}

double Between(CpuContext* ctx, double part, Clock::time_point showAt) {   // gives the ms it took
    auto t = Clock::now();
    ++g_picture;
    DrawBetween(ctx, part, showAt);
    if (g_tick >= g_slow.from && g_tick < g_slow.to) std::this_thread::sleep_for(std::chrono::milliseconds(g_slow.ms));
    // Sound and timers fall due meanwhile
    const CpuContext registers = *ctx;
    VI_HLE_ProcessRetracesDeferred(1);
    // The music is played by a thread that wants its turn after every block of sound, as it gets while the game waits.
    for (int i = 0; i < 16; ++i) {
        OS_HLE_ProcessAlarmsDeferred(8);
        const bool more = Audio_HLE_PollOneBlock();
        const int32_t interrupts = OS__DisableInterrupts_801a65ac();
        ctx->gpr[3] = 0;
        SelectThread_801a9c08(ctx);
        OS__RestoreInterrupts_801a65d4(interrupts);
        *ctx = registers;
        if (!more) break;
    }
    const double took = std::min(Since(t), 25.0);
    g_ours += (took - g_ours) * 0.05;
    g_drew = g_tick;
    return took;
}

void BeforeFlip() {
    if (g_slow.game) std::this_thread::sleep_for(std::chrono::milliseconds(g_slow.game));
    if (g_left != Clock::time_point{}) { auto t = g_left; const double ms = Since(t); g_games += (std::min(ms, 60.0) - g_games) * 0.1; }
    if (g_instead) aurora_skip_next_presentation();
    g_instead = g_unseen = false;
    g_leftOut = 0;
}
void AfterFlip(CpuContext* ctx) {
    // WIICOMPILED_SMOOTH_FLIP=<n>: as if somebody switched the setting every n game frames.
    static const char* const flip = std::getenv("WIICOMPILED_SMOOTH_FLIP");
    static const uint32_t every = flip ? uint32_t(std::max(1, std::atoi(flip))) : 0;
    if (every && g_tick % every == 0) FfccSmooth::SetEnabled(!FfccSmooth::Enabled());
    g_left = {};
    if (!FfccSmooth::Enabled() || R32(kGraphic + 0xC) == 0 || R32(kSystem + 0x1254) == 1) { g_known = false; return; }
    if (!g_now.p) for (Snapshot* const s : {&g_now, &g_before}) s->p = static_cast<uint8_t*>(std::calloc(size_t(kRamSize) + kHighSize, 1));
    const auto before = Clock::now();
    std::swap(g_now, g_before);
    ChooseChunks();
    Copy(false, [](uint32_t, size_t) {});
    MakeStill();
    if (!g_known) { g_known = true; g_next = {}; return; }
    LookAtCamera();
    if (FfccSmooth::WorldTurned()) return;
    const auto start = VI_HLE_LastRetrace();
    const auto after = [](double ms) { return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms)); };
    constexpr double kTickMs = kTick * 1000, kShown = 6.5;             // the game's own pictures appear this long after the retrace
    g_picture = 0;
    if (const int n = FixedPictures(); n > 1) for (int i = 1; i < n; ++i) Between(ctx, double(i) / n, start + after(kTickMs * i / n + kShown));
    else {
        // As many as the screen shows, or an even part of that if there is no time for all of them.
        // One slow frame (a load, a new effect) does not count; the averages do.
        static double late = 0;                                        // ms after the retrace until our turn
        if (g_measureAnew) { g_ours = kOurs; g_games = kGames; g_share = 1; g_tight = g_easy = 0; g_slower = g_drew = g_tick; late = 0; g_measureAnew = false; }
        late += (std::min(std::chrono::duration<double, std::milli>(before - start).count(), 20.0) - late) * 0.1;
        const double refresh = ScreenRefresh(), room = kTickMs - 2 - g_games - late;
        const auto cost = [&](int share) { return refresh / share / kGameRate * g_ours; };
        // A load costs a few pictures, left out below; only what goes on for a second is worth another rate.
        g_tight = cost(g_share) > room ? g_tight + 1 : 0;
        g_easy = g_share > 1 && cost(g_share - 1) < room * 0.93 ? g_easy + 1 : 0;
        if (g_tight > 25 && refresh / g_share > kGameRate * 1.2) { ++g_share; g_slower = g_tick; g_tight = g_easy = 0; }
        else if (g_easy > 50 && g_tick - g_slower > 75) { --g_share; g_slower = g_tick; g_tight = g_easy = 0; }
        const double rate = refresh / g_share, each = rate / kGameRate;
        const int whole = int(std::lround(each));
        // A heavy moment: leave pictures out, so that the game itself is never late.
        const auto time = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count() + g_ours + g_games < kTickMs - 1.5; };
        if (whole >= 1 && std::fabs(each - whole) < 0.02 * each) {      // the game's own pictures fit in
            for (int i = 1; i < whole && time(); ++i) Between(ctx, double(i) / whole, start + after(kTickMs * i / whole + kShown));
        } else if (rate > kGameRate * 1.04) {
            const auto step = after(1000 / rate);
            const auto end = start + after(kTickMs);
            if (g_next <= start || g_next > start + 2 * step) g_next = start + step;
            for (g_instead = true; g_next <= end; g_next += step) {
                if (g_instead && time()) Between(ctx, std::chrono::duration<double, std::milli>(g_next - start).count() / kTickMs, g_next + after(kShown));
                else { g_instead = false; ++g_dropped; }
            }
        }
        // What a picture costs shows only by drawing one: after five seconds without, try, or it would never start again.
        if (refresh > kGameRate * 1.2 && g_tick - g_drew > 125 && g_games + late + kOurs < kTickMs - 1.5) g_ours = Between(ctx, 0.5, start + after(kTickMs / 2 + kShown));
        static uint32_t told = 0;
        if (FfccStats::Enabled() && g_tick - told >= 125) {
            told = g_tick;
            AuroraPresentTiming shown{};
            aurora_get_present_timing(&shown);
            if (g_chunks.size() > kRamSize / kChunk) RT_LOGF(RT_TAG_GX, "smooth: menus and friends use %zu KB\n", (g_chunks.size() - kRamSize / kChunk) * kChunk / 1024);
            RT_LOGF(RT_TAG_GX, "smooth: %d of %d pieces of memory in use; screen %.1f Hz, showing %.1f a second (measured %.1f, uneven by %.2f ms, slow ones %.1f ms); %.1f ms each, the game itself %.1f, starts at %.1f, left out %d\n", int(std::count_if(g_chunks.begin(), g_chunks.end(), [](uint32_t c) { return !GuestFlat::IsStill(c); })), int(g_chunks.size()), refresh, rate, shown.framesPerSecond, shown.jitterMs, shown.p95FrameTimeMs, g_ours, g_games, late, g_dropped);
        }
    }
    static const bool check = std::getenv("WIICOMPILED_SMOOTH_CHECK") != nullptr;
    if (check) DrawBetween(ctx, 1, start, true);
    g_picture = 0;
    // WIICOMPILED_SMOOTH_UNSEEN=0: the game's own pictures are always whole; 1: never, and not shown either.
    static const char* const unseen = std::getenv("WIICOMPILED_SMOOTH_UNSEEN");
    if (unseen && *unseen != '0' && FixedPictures() > 1) g_instead = true;
    g_unseen = g_instead && !(unseen && *unseen == '0');
    g_left = Clock::now();
}
} // namespace SmoothImpl

namespace FfccSmooth {
bool Unseen() { return LeftOut(); }
bool KeepsCopy(CpuContext* ctx, uint32_t to, uint32_t place, uint32_t size) {
    const auto find = [&] { return std::find_if(g_copies.begin(), g_copies.end(), [&](const ScreenCopy& c) { return c.to == to && c.place == place && c.size == size; }); };
    std::erase_if(g_copies, [](const ScreenCopy& c) { return g_tick - c.tick > 1; });
    if (g_drawing) {
        const auto known = find();
        if (known == g_copies.end()) g_copies.push_back({to, place, size, g_tick, g_again, 1});
        else { known->ticks += known->tick != g_tick; known->tick = g_tick; known->again = g_again; }
        return false;
    }
    if (!LeftOut()) return false;
    // WIICOMPILED_SMOOTH_AGAIN: draws again for every copy, as is otherwise rare.
    static const bool always = std::getenv("WIICOMPILED_SMOOTH_AGAIN") != nullptr;
    if (const auto known = find(); !always && known != g_copies.end()) {
        if (known->again && known->tick == g_tick) return true;
        if (known->ticks > 2) return false;           // less often may be an effect that wants it once, seen first in a picture of ours
    }
    DrawAgain(ctx);
    if (FfccStats::Enabled()) RT_LOGF(RT_TAG_GX, "smooth: a copy of the screen to %08X was wanted, drawn again\n", to);
    return find() != g_copies.end();
}
}

extern "C" void smooth_flip_80047528(CpuContext* ctx) { SmoothImpl::BeforeFlip(); func_80047528(ctx); SmoothImpl::AfterFlip(ctx); ++SmoothImpl::g_tick; }
REGISTER_NATIVE_FUNCTION_AS(0x80047528, smooth_flip_80047528, "smooth_flip_80047528");

// CGraphicPcs::drawScreenFade. The game counts its fades on just before it draws, after the pictures in between were made
// from the count before. Its own picture shows that one, or every game frame the light would jump ahead and back again.
// A fade that has just begun or was set anew is left alone: it may hide something.
extern "C" void smooth_fades_80045178(CpuContext* ctx) {
    FfccWide::Screen whole;
    using namespace SmoothImpl;
    constexpr uint32_t kFades = 0x80268E90u + 4, kFadeSize = 0x2C;
    if (g_drawing || !g_known || !g_now.p) { func_80045178(ctx); return; }
    uint8_t* const live = ::Memory::GetPointer(kFades, 4 * kFadeSize);
    uint8_t kept[4 * kFadeSize];
    std::memcpy(kept, live, sizeof(kept));
    for (uint32_t i = 0; i < 4; ++i) {
        uint8_t* const f = live + i * kFadeSize; const uint8_t* const before = &g_now[At(kFades + i * kFadeSize)];
        const auto word = [](const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
        if (i == 1) {                                 // the script sets its two colours
            if ((word(f) || word(f + 0x10)) && (word(before) || word(before + 0x10)) && std::memcmp(f + 0x10, before + 0x10, 8) == 0 &&
                std::abs(f[0xB] - before[0xB]) < 64 && std::abs(f[0xF] - before[0xF]) < 64) std::memcpy(f + 8, before + 8, 8);
        } else if (word(before) == word(f) + 1 && std::memcmp(f + 4, before + 4, 0x10) == 0) std::memcpy(f, before, kFadeSize);
    }
    func_80045178(ctx);
    std::memcpy(live, kept, sizeof(kept));
}
REGISTER_NATIVE_FUNCTION_AS(0x80045178, smooth_fades_80045178, "smooth_fades_80045178");

extern "C" void smooth_pose_80071b64(CpuContext* ctx) { if (!SmoothImpl::g_drawing) SmoothImpl::NotePose(ctx->gpr[3]); SmoothImpl::Pose(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80071B64, smooth_pose_80071b64, "smooth_pose_80071b64");
extern "C" void smooth_swing_80071078(CpuContext* ctx) { if (!SmoothImpl::Swing(ctx)) func_80071078(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80071078, smooth_swing_80071078, "smooth_swing_80071078");

extern "C" void smooth_model_80074598(CpuContext* ctx) {
    if (!SmoothImpl::g_drawing) SmoothImpl::NoteDrawn(ctx->gpr[3]);
    const uint32_t model = ::Memory::Read32(ctx->gpr[3] + 0x168);
    FfccWide::Pulled pulled(model != 0 && ::Memory::Read32(model + 0xF0) == 0x8012E130u);      // SB_BeforeDrawCallback: the screen breaks to pieces
    func_80074598(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80074598, smooth_model_80074598, "smooth_model_80074598");

#endif
