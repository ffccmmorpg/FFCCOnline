// FFCC port: debugging aids, off unless the environment asks for them.
//
//   WIICOMPILED_START_SCRIPT=<name> - boot straight into a scene script (dvd/cft/<name>.cft, e.g. "world").
//       This is the game's own "-f <name>" launch option (FFCC-Decomp src/main.cpp), which retail discs
//       cannot pass: CGame::Create reads the name from Game.m_startScriptName.
//   WIICOMPILED_FX_SHOTS=<n> - log calls to the framebuffer-warping effects and, with
//       WIICOMPILED_SHOT_DIR set, capture every n-th one.
//   WIICOMPILED_SKIP=<hexaddr>[,...] - leave out one of the drawing functions hooked below, to find
//       which one draws something.
//   WIICOMPILED_POKE8=<hexaddr>=<hexbyte>[@<n>][,...] - hold guest bytes at a value (applied once per scene
//       frame; @n: from that scene frame on).
//   WIICOMPILED_RECORD=<first>,<last>[,<step>] - with WIICOMPILED_SHOT_DIR set, capture consecutive scene
//       frames as n<number>.png, to see flicker.
//       "WIICOMPILED_RECORD=film": while the file film.txt is there, a picture per game step (25 a second), as f<number>.png.
//       "WIICOMPILED_RECORD=smooth": the same with the pictures in between, f<number>_<k>.png being on the way to f<number>.
//   WIICOMPILED_TEXTURE_FLIP=<n> - switch between the disc's and the replacement textures every n scene
//       frames (disc first), to compare them from the same spot.
#include "ffcc_wide.h"
#include "hle_stubs.h"
#include "ffcc_smooth.h"
#include "abi_bridge.h"
#include "runtime_log.h"
#include "memory.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccSeasons { void Tick(); }

namespace aurora::gfx { uint32_t current_frame() noexcept; }

namespace {
constexpr uint32_t kGame = 0x8021EEC0u;
constexpr uint32_t kStartScriptName = kGame + 0xC8F4u;   // char[256]
constexpr size_t kMaxScriptName = 64;

struct Poke { uint32_t address; uint8_t value; uint32_t from; };

void ApplyPokes() {
    static const auto pokes = [] {
        std::vector<Poke> out;
        if (const char* e = std::getenv("WIICOMPILED_POKE8")) {
            for (char* p = const_cast<char*>(e); *p != 0;) {
                const uint32_t addr = std::strtoul(p, &p, 16);
                if (*p != '=') break;
                const uint8_t value = uint8_t(std::strtoul(p + 1, &p, 16));
                out.push_back({addr, value, *p == '@' ? uint32_t(std::strtoul(p + 1, &p, 10)) : 0u});
                if (*p == ',') ++p;
            }
        }
        return out;
    }();
    static uint32_t frame = 0;
    for (const Poke& poke : pokes) if (frame >= poke.from) ::Memory::Write8(poke.address, poke.value);
    ++frame;
}

void Record() {
    static uint32_t first = 1, last = 0, step = 1, frame = 0;
    static const char* const dir = [] {
        const char* e = std::getenv("WIICOMPILED_RECORD");
        if (e != nullptr) std::sscanf(e, "%u,%u,%u", &first, &last, &step);
        return e != nullptr && step > 0 ? std::getenv("WIICOMPILED_SHOT_DIR") : nullptr;
    }();
    if (dir == nullptr) return;
    static const bool smooth = std::string(std::getenv("WIICOMPILED_RECORD")) == "smooth", film = smooth || std::string(std::getenv("WIICOMPILED_RECORD")) == "film";
    if (film) {
        static uint32_t taken = 0;
        std::error_code ec;
        const bool between = FfccSmooth::Drawing();
        if ((between && (!smooth || taken == 0)) || !std::filesystem::exists(std::string(dir) + "/film.txt", ec)) return;
        char name[32];
        if (between) std::snprintf(name, sizeof(name), "/f%05u_%d.png", taken - 1, int(FfccSmooth::Picture()));
        else { std::snprintf(name, sizeof(name), "/f%05u.png", taken++); if (FfccSmooth::Unseen()) return; }
        aurora_request_frame_capture(aurora::gfx::current_frame() + 1u, (std::string(dir) + name).c_str());
        return;
    }
    if (FfccSmooth::Drawing()) {                         // n<frame>_<k>.png: on the way to that frame
        if (frame >= first && frame <= last && (frame - first) % step == 0) {
            const std::string path = std::string(dir) + "/n" + std::to_string(frame) + "_" + std::to_string(FfccSmooth::Picture()) + ".png";
            aurora_request_frame_capture(aurora::gfx::current_frame() + 1u, path.c_str());
        }
        return;
    }
    if (const uint32_t n = frame++; !FfccSmooth::Unseen() && n >= first && n <= last && (n - first) % step == 0) {
        const std::string path = std::string(dir) + "/n" + std::to_string(n) + ".png";
        aurora_request_frame_capture(aurora::gfx::current_frame() + 1u, path.c_str());
    }
}

void FlipTextures() {
    static const uint32_t every = [] {
        const char* e = std::getenv("WIICOMPILED_TEXTURE_FLIP");
        return e != nullptr ? uint32_t(std::strtoul(e, nullptr, 10)) : 0u;
    }();
    static uint32_t frame = 0;
    if (every != 0) aurora_set_texture_replacements((frame++ / every) % 2 != 0);
}

bool Skipped(uint32_t address) {
    static const auto skipped = [] {
        std::vector<uint32_t> out;
        if (const char* e = std::getenv("WIICOMPILED_SKIP")) {
            for (char* p = const_cast<char*>(e); *p != 0; p += (*p == ',')) {
                char* end = p;
                out.push_back(std::strtoul(p, &end, 16));
                if (end == p) break;
                p = end;
            }
        }
        return out;
    }();
    for (const uint32_t a : skipped) if (a == address) return true;
    return false;
}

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

extern "C" void func_800148F4(CpuContext* ctx);   // CGame::Draw
extern "C" void draw_pokes_800148f4(CpuContext* ctx) { if (!FfccSmooth::Drawing()) { ApplyPokes(); FfccSeasons::Tick(); FlipTextures(); } Record(); func_800148F4(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800148F4, draw_pokes_800148f4, "draw_pokes_800148f4");

// Registered one by one: the translator finds overrides by scanning for literal addresses.
extern "C" void func_8008EEC8(CpuContext* ctx);
extern "C" void note_8008eec8(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationShp", calls); FfccWide::Screen whole; if (!Skipped(0x8008EEC8u)) func_8008EEC8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8008EEC8, note_8008eec8, "note_8008eec8");
extern "C" void func_8009159C(CpuContext* ctx);
extern "C" void note_8009159c(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationScreen", calls); FfccWide::Screen whole; if (!Skipped(0x8009159Cu)) func_8009159C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8009159C, note_8009159c, "note_8009159c");
extern "C" void func_800D19F0(CpuContext* ctx);
extern "C" void note_800d19f0(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("YmDeformationMdl", calls); FfccWide::Screen whole; if (!Skipped(0x800D19F0u)) func_800D19F0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800D19F0, note_800d19f0, "note_800d19f0");
extern "C" void func_800DC9A0(CpuContext* ctx);
extern "C" void note_800dc9a0(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("Crystal", calls); FfccWide::Screen whole; if (!Skipped(0x800DC9A0u)) func_800DC9A0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800DC9A0, note_800dc9a0, "note_800dc9a0");
extern "C" void func_8013E694(CpuContext* ctx);
extern "C" void note_8013e694(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("Crystal2", calls); FfccWide::Screen whole; if (!Skipped(0x8013E694u)) func_8013E694(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8013E694, note_8013e694, "note_8013e694");
extern "C" void func_800DDAF8(CpuContext* ctx);
extern "C" void note_800ddaf8(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("BlurChara", calls); FfccWide::Screen whole; if (!Skipped(0x800DDAF8u)) func_800DDAF8(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800DDAF8, note_800ddaf8, "note_800ddaf8");
extern "C" void func_8012D458(CpuContext* ctx);
extern "C" void note_8012d458(CpuContext* ctx) { static uint32_t calls = 0; NoteEffect("ScreenBreak", calls); if (!Skipped(0x8012D458u)) func_8012D458(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8012D458, note_8012d458, "note_8012d458");

// Skippable drawing helpers (WIICOMPILED_SKIP).
extern "C" void func_8003E71C(CpuContext* ctx);   // CMaterialMan::SetShadow
extern "C" void skip_8003e71c(CpuContext* ctx) { if (!Skipped(0x8003E71Cu)) func_8003E71C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8003E71C, skip_8003e71c, "skip_8003e71c");
extern "C" void func_8003E904(CpuContext* ctx);   // CMaterialMan::SetFullScreenShadow
extern "C" void skip_8003e904(CpuContext* ctx) { if (!Skipped(0x8003E904u)) func_8003E904(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8003E904, skip_8003e904, "skip_8003e904");
extern "C" void func_80042180(CpuContext* ctx);   // CMaterialMan::addtev_full_shadow
extern "C" void skip_80042180(CpuContext* ctx) { if (!Skipped(0x80042180u)) func_80042180(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80042180, skip_80042180, "skip_80042180");
extern "C" void func_8002E27C(CpuContext* ctx);   // COctTree::DrawCharaShadow
extern "C" void skip_8002e27c(CpuContext* ctx) { if (!Skipped(0x8002E27Cu)) func_8002E27C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8002E27C, skip_8002e27c, "skip_8002e27c");
extern "C" void func_80031178(CpuContext* ctx);   // CMapMng::DrawMapShadow
extern "C" void skip_80031178(CpuContext* ctx) { if (!Skipped(0x80031178u)) func_80031178(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80031178, skip_80031178, "skip_80031178");
extern "C" void func_80042814(CpuContext* ctx);   // CMaterialMan::addtev_lightmap
extern "C" void skip_80042814(CpuContext* ctx) { if (!Skipped(0x80042814u)) func_80042814(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80042814, skip_80042814, "skip_80042814");
extern "C" void func_800424D0(CpuContext* ctx);   // CMaterialMan::addtev_shadow
extern "C" void skip_800424d0(CpuContext* ctx) { if (!Skipped(0x800424D0u)) func_800424D0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800424D0, skip_800424d0, "skip_800424d0");
extern "C" void func_80027B24(CpuContext* ctx);   // CMapMesh::DrawMesh
extern "C" void skip_80027b24(CpuContext* ctx) { if (!Skipped(0x80027B24u)) func_80027B24(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80027B24, skip_80027b24, "skip_80027b24");
extern "C" void func_80065384(CpuContext* ctx);   // pppDrawMdl
extern "C" void skip_80065384(CpuContext* ctx) { if (!Skipped(0x80065384u)) func_80065384(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80065384, skip_80065384, "skip_80065384");
extern "C" void func_800654B4(CpuContext* ctx);   // pppDrawShape
extern "C" void skip_800654b4(CpuContext* ctx) { if (!Skipped(0x800654B4u)) func_800654B4(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800654B4, skip_800654b4, "skip_800654b4");
extern "C" void func_8007096C(CpuContext* ctx);   // CChara::CModel::Draw
extern "C" void func_8003CA30(CpuContext* ctx);   // CMaterialSet::SetTextureSet
extern "C" void func_80043F48(CpuContext* ctx);   // CTexAnimSet::SetTexGen
extern "C" void skip_8007096c(CpuContext* ctx) {
    // What an effect hangs on a character is drawn with it.
    const auto bare = [&] { for (uint32_t at = 0xF0; at <= 0x108; at += 4) if (Memory::Read32(ctx->gpr[3] + at)) return false; return true; };
    if (Skipped(0x8007096Cu)) return;
    if (!FfccSmooth::Unseen() || !bare()) { func_8007096C(ctx); return; }
    // Its textures and where they are scrolled to stay behind, and the next picture may use them before it draws this one.
    const uint32_t model = ctx->gpr[3], materials = Memory::Read32(Memory::Read32(model + 0xA4) + 0x24), scrolls = Memory::Read32(model + 0xD4);
    if (Memory::ReadFloat32(model + 0x9C) == 0) return;
    ctx->gpr[3] = materials; ctx->gpr[4] = Memory::Read32(model + 0xB0); func_8003CA30(ctx);
    if (scrolls != 0) { ctx->gpr[3] = scrolls; func_80043F48(ctx); }
}
extern "C" void func_80070690(CpuContext* ctx);   // CChara::CModel::DrawShadow
extern "C" void unseen_80070690(CpuContext* ctx) { if (!FfccSmooth::Unseen() || Memory::Read32(ctx->gpr[3] + 0xF8) || Memory::Read32(ctx->gpr[3] + 0x100)) func_80070690(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80070690, unseen_80070690, "unseen_80070690");
extern "C" void func_8002E338(CpuContext* ctx);   // COctTree::Draw
extern "C" void unseen_8002e338(CpuContext* ctx) { if (!FfccSmooth::Unseen()) func_8002E338(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8002E338, unseen_8002e338, "unseen_8002e338");
REGISTER_NATIVE_FUNCTION_AS(0x8007096C, skip_8007096c, "skip_8007096c");
extern "C" void func_80087FD0(CpuContext* ctx);   // pppDrawMdlTs
extern "C" void skip_80087fd0(CpuContext* ctx) { if (!Skipped(0x80087FD0u)) func_80087FD0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80087FD0, skip_80087fd0, "skip_80087fd0");
extern "C" void func_8008A38C(CpuContext* ctx);   // pppRenderYmDrawMdlTexAnm
extern "C" void skip_8008a38c(CpuContext* ctx) { if (!Skipped(0x8008A38Cu)) func_8008A38C(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x8008A38C, skip_8008a38c, "skip_8008a38c");

#endif
