#include "online_sound.h"

#include "online_draw.h"
#include "online_people.h"
#include "online_share.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" {
void func_800C4FD8(CpuContext* ctx);   // CSound::AddNoFreeWave(wave)
void func_800C66BC(CpuContext* ctx);   // CSound::LoadWave(wave)
void func_800C6C90(CpuContext* ctx);   // CSound::FadeOutBgm(frames)
void func_800C6CBC(CpuContext* ctx);   // CSound::StopBgm()
void func_800C6CE4(CpuContext* ctx);   // CSound::PlayNextBgm(music)
void func_800C6D4C(CpuContext* ctx);   // CSound::CrossPlayBgm(music, frames)
void func_800C6DCC(CpuContext* ctx);   // CSound::PlayBgm(music)
void func_800C6E4C(CpuContext* ctx);   // CSound::LoadBgm(music)
void func_800C6FB0(CpuContext* ctx);   // CSound::LoadWaveASync(wave, slot, wait)
}

namespace FfccOnline {
namespace SoundCode {
using Mem = ::Memory;
constexpr uint32_t kSound = 0x802F26D4u;
constexpr int kMusicNow = 0, kWaveNow = 1;              // the scripts' variables for both
constexpr int kMostMusic = 400, kMostWave = 600;

int g_music = 0;                                        // what plays, 0: nothing, or it fades out
std::vector<int> g_ready, g_kept;                       // music loaded since the last fade; sounds kept for the next scene
int g_wave = 0;                                         // the instruments of the music
Json g_take;

void Now(int music) {
    static const bool log = std::getenv("WIICOMPILED_ONLINE_LOG") != nullptr;
    if (log && music != g_music) RT_LOG(RT_TAG_OS) << "sound: music " << music << std::endl;
    g_music = music;
}
// The map starts a place's music only when its script does not hold it for playing already: it has to know of the silence.
void Silence() { Now(0); g_ready.clear(); if (SceneName() == "world") Mem::Write32(ScriptGlobal(kMusicNow), 0); }
void Ready(int music) { if (std::find(g_ready.begin(), g_ready.end(), music) == g_ready.end()) g_ready.push_back(music); if (g_ready.size() > 4) g_ready.erase(g_ready.begin()); }

struct State { int music = 0, wave = 0, now = 0, waveNow = 0; std::vector<int> ready, kept; };
bool Read(const Json& j, State& s) {
    const std::vector<Json>& v = j.Items();
    if (v.size() != 6) return false;
    const auto one = [](const Json& n, int most) { const int64_t i = n.Int(); return i > 0 && i < most ? int(i) : 0; };
    s.music = one(v[0], kMostMusic); s.wave = one(v[1], kMostWave); s.now = one(v[2], kMostMusic); s.waveNow = one(v[3], kMostWave);
    for (const Json& n : v[4].Items()) if (const int i = one(n, kMostMusic); i && s.ready.size() < 4) s.ready.push_back(i);
    for (const Json& n : v[5].Items()) if (const int i = one(n, kMostWave); i && s.kept.size() < 4) s.kept.push_back(i);
    return true;
}
void Play(CpuContext* ctx, const State& s) {
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    if (s.music != g_music || !s.music) GameCall(ctx, 0x800C6CBC, kSound);
    for (const int w : s.kept) { GameCall(ctx, 0x800C66BC, kSound, uint32_t(w)); GameCall(ctx, 0x800C4FD8, kSound, uint32_t(w)); }
    if (s.music) {
        if (s.wave) GameCall(ctx, 0x800C66BC, kSound, uint32_t(s.wave));
        for (const int m : s.ready) GameCall(ctx, 0x800C6E4C, kSound, uint32_t(m));
        GameCall(ctx, 0x800C6E4C, kSound, uint32_t(s.music));
        if (s.music != g_music) GameCall(ctx, 0x800C6DCC, kSound, uint32_t(s.music));
    }
    *ctx = saved;
    Mem::Write32(ScriptGlobal(kMusicNow), uint32_t(s.music ? s.now : 0)); Mem::Write32(ScriptGlobal(kWaveNow), uint32_t(s.waveNow));
    RT_LOG(RT_TAG_OS) << "online: the caravan's music " << s.music << ", instruments " << s.wave << std::endl;
}
} // namespace SoundCode

Json SoundState() {
    using namespace SoundCode;
    Json out = Json::List(), ready = Json::List(), kept = Json::List();
    for (const int m : g_ready) ready.Add(int64_t(m));
    for (const int w : g_kept) kept.Add(int64_t(w));
    out.Add(int64_t(g_music)); out.Add(int64_t(g_wave));
    out.Add(int64_t(Mem::Read32(ScriptGlobal(kMusicNow)))); out.Add(int64_t(Mem::Read32(ScriptGlobal(kWaveNow))));
    out.Add(std::move(ready)); out.Add(std::move(kept));
    return out;
}

void SoundTake(const Json& state) { SoundCode::g_take = state; }

void SoundFade(CpuContext* ctx, const Json& state) {
    using namespace SoundCode;
    State s;
    if (!g_music || !Read(state, s) || s.music == g_music) return;
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    GameCall(ctx, 0x800C6C90, kSound, 45);
    *ctx = saved;
}

void SoundLeaving(CpuContext* ctx) {
    using namespace SoundCode;
    if (State s; Read(std::exchange(g_take, Json()), s)) Play(ctx, s);
    g_kept.clear();
}

void SoundJoin(CpuContext* ctx, const Json& state) {
    using namespace SoundCode;
    State s;
    if (!Read(state, s) || !s.music || s.music == g_music || std::find(s.ready.begin(), s.ready.end(), g_music) != s.ready.end()) return;
    s.kept.clear();
    Play(ctx, s);
}

// Whoever touches an exit has its script fade the music and note the next instruments; 50 frames later the exit plays the tune
// that belongs to them. Those who are taken along never touch it: their old music went on without its instruments, into silence.
int SoundAhead() {
    using namespace SoundCode;
    const uint32_t wave = Mem::Read32(ScriptGlobal(kWaveNow));
    return g_music == 0 && wave < uint32_t(kMostWave) ? int(wave) : -1;
}

void SoundExit(CpuContext* ctx, int wave) {
    using namespace SoundCode;
    if (wave < 0 || wave >= kMostWave) return;
    if (g_music) {
        const CpuContext saved = *ctx;
        ctx->gpr[1] -= 0x400;
        GameCall(ctx, 0x800C6C90, kSound, 100);
        *ctx = saved;
    }
    Mem::Write32(ScriptGlobal(kWaveNow), uint32_t(wave));
    RT_LOG(RT_TAG_OS) << "online: the music fades with the friends, next instruments " << wave << std::endl;
}

} // namespace FfccOnline

using namespace FfccOnline;
using namespace FfccOnline::SoundCode;

extern "C" void online_musicfade_800c6c90(CpuContext* ctx) { Silence(); func_800C6C90(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6C90, online_musicfade_800c6c90, "online_musicfade_800c6c90");
extern "C" void online_musicstop_800c6cbc(CpuContext* ctx) { Silence(); func_800C6CBC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6CBC, online_musicstop_800c6cbc, "online_musicstop_800c6cbc");
extern "C" void online_musicnext_800c6ce4(CpuContext* ctx) { Now(int(ctx->gpr[4])); func_800C6CE4(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6CE4, online_musicnext_800c6ce4, "online_musicnext_800c6ce4");
extern "C" void online_musiccross_800c6d4c(CpuContext* ctx) { Now(int(ctx->gpr[4])); func_800C6D4C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6D4C, online_musiccross_800c6d4c, "online_musiccross_800c6d4c");
extern "C" void online_musicplay_800c6dcc(CpuContext* ctx) { Now(int(ctx->gpr[4])); func_800C6DCC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6DCC, online_musicplay_800c6dcc, "online_musicplay_800c6dcc");
extern "C" void online_musicload_800c6e4c(CpuContext* ctx) { Ready(int(ctx->gpr[4])); func_800C6E4C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6E4C, online_musicload_800c6e4c, "online_musicload_800c6e4c");
static void Instruments(int wave) { if (wave >= 100 && wave < 340) g_wave = wave; }
extern "C" void online_waveload_800c66bc(CpuContext* ctx) { Instruments(int(ctx->gpr[4])); func_800C66BC(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C66BC, online_waveload_800c66bc, "online_waveload_800c66bc");
extern "C" void online_waveasync_800c6fb0(CpuContext* ctx) { Instruments(int(ctx->gpr[4])); func_800C6FB0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C6FB0, online_waveasync_800c6fb0, "online_waveasync_800c6fb0");
extern "C" void online_wavekeep_800c4fd8(CpuContext* ctx) { if (g_kept.size() < 4) g_kept.push_back(int(ctx->gpr[4])); func_800C4FD8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800C4FD8, online_wavekeep_800c4fd8, "online_wavekeep_800c4fd8");

#endif // RECOMP_PROJECT_FFCC
