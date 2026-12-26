// FFCC port: debugging aids, off unless the environment asks for them.
//
//   WIICOMPILED_START_SCRIPT=<name> - boot straight into a scene script (dvd/cft/<name>.cft, e.g. "world").
//       This is the game's own "-f <name>" launch option (FFCC-Decomp src/main.cpp), which retail discs
//       cannot pass: CGame::Create reads the name from Game.m_startScriptName.
//   WIICOMPILED_FX_SHOTS=<n> - log calls to the framebuffer-warping effects and, with
//       WIICOMPILED_SHOT_DIR set, capture every n-th one.
#include "hle_stubs.h"
#include "abi_bridge.h"
#include "runtime_log.h"
#include "memory.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include <cstdint>
#include <cstdlib>
#include <string>

#if defined(RECOMP_PROJECT_FFCC)

namespace aurora::gfx { uint32_t current_frame() noexcept; }

namespace {
constexpr uint32_t kGame = 0x8021EEC0u;
constexpr uint32_t kStartScriptName = kGame + 0xC8F4u;   // char[256]
constexpr size_t kMaxScriptName = 64;

void NoteEffect(const char* name, uint32_t& calls) {
    static const int every = [] { const char* e = std::getenv("WIICOMPILED_FX_SHOTS"); return e ? std::atoi(e) : 0; }();
    if (every <= 0) return;
    const uint32_t n = calls++;
    if (n % uint32_t(every) != 0 || n / uint32_t(every) >= 12) return;
    RT_LOG(RT_TAG_GX) << "effect " << name << " call " << n << std::endl;
    if (const char* dir = std::getenv("WIICOMPILED_SHOT_DIR")) {
        const std::string path = std::string(dir) + "/fx_" + name + "_" + std::to_string(n) + ".png";
        aurora_request_frame_capture(aurora::gfx::current_frame() + 1u, path.c_str());
    }
}
} // namespace

extern "C" void func_80015610(CpuContext* ctx);   // CGame::Create, translated body
extern "C" void create_start_script_80015610(CpuContext* ctx) {
    if (const char* name = std::getenv("WIICOMPILED_START_SCRIPT"); name != nullptr && *name != 0) {
        const std::string script = std::string(name).substr(0, kMaxScriptName);
        for (size_t i = 0; i <= script.size(); ++i) {
            ::Memory::Write8(kStartScriptName + uint32_t(i), uint8_t(i < script.size() ? script[i] : 0));
        }
        RT_LOG(RT_TAG_OS) << "start script: " << script << std::endl;
    }
    func_80015610(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80015610, create_start_script_80015610, "create_start_script_80015610");

// Registered one by one: the translator finds overrides by scanning for literal addresses.
extern "C" void func_8008EEC8(CpuContext* ctx);
extern "C" void note_8008eec8(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationShp", calls); func_8008EEC8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8008EEC8, note_8008eec8, "note_8008eec8");
extern "C" void func_8009159C(CpuContext* ctx);
extern "C" void note_8009159c(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationScreen", calls); func_8009159C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8009159C, note_8009159c, "note_8009159c");
extern "C" void func_800D19F0(CpuContext* ctx);
extern "C" void note_800d19f0(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationMdl", calls); func_800D19F0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800D19F0, note_800d19f0, "note_800d19f0");
extern "C" void func_800DC9A0(CpuContext* ctx);
extern "C" void note_800dc9a0(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("Crystal", calls); func_800DC9A0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800DC9A0, note_800dc9a0, "note_800dc9a0");
extern "C" void func_8013E694(CpuContext* ctx);
extern "C" void note_8013e694(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("Crystal2", calls); func_8013E694(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8013E694, note_8013e694, "note_8013e694");
extern "C" void func_800DDAF8(CpuContext* ctx);
extern "C" void note_800ddaf8(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("BlurChara", calls); func_800DDAF8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800DDAF8, note_800ddaf8, "note_800ddaf8");
extern "C" void func_8012D458(CpuContext* ctx);
extern "C" void note_8012d458(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("ScreenBreak", calls); func_8012D458(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8012D458, note_8012d458, "note_8012d458");

#endif
