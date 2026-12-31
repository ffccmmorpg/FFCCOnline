// Three things about the files the game's sound comes from.
//
// Waiting for a file. The game has one read buffer. A finished file keeps it until its owner has taken the data out, and
// no other file is read until then. Music streams from the disc in pieces, which CSound::loadWaveFrame takes out once per
// frame. The same function also loads a new set of sounds and, asked to, waits right there until it is read. If a piece
// of music has just come in, the sounds wait for the buffer and the music waits for the function to go on: forever.
// CFile::Read has the way out for its own files: whatever is in the buffer goes back into the queue and is read again
// later (CFile::BackAllFilesToQueue). Here the same is done for every wait that could not end otherwise.
//
// The opening's sound memory. The scene "ff44_1" gives most of the sound memory to itself (CSound::Realloc(1)) and it is
// given back (Realloc(0)) after its end. Whoever skips that has to give it back, or the sounds of every later level go
// where there is no memory, and the opening's song streams on in the background.
//
// The orders to the sound driver. They wait in a ring of 256 until the driver's thread has its turn, every few
// milliseconds. Here a level is loaded without a pause and gives several hundred at once: the oldest were written over
// before anybody had read them, and those are the level's own sounds, its gates, bridges and floor plates. So the ring
// is emptied whenever it is half full.
#include "abi_bridge.h"
#include "ffcc_sound_files.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" void func_800134F4(CpuContext* ctx);   // CFile::kick
extern "C" void func_80013258(CpuContext* ctx);   // CFile::CheckQueue
extern "C" void func_800137B0(CpuContext* ctx);   // CFile::Read
extern "C" void func_801BDB10(CpuContext* ctx);   // RedSound: _EntryExecCommand
extern "C" void func_801BDBD0(CpuContext* ctx);   // RedSound: _ExecuteCommand
extern "C" void func_800C7A28(CpuContext* ctx);   // CSound::Realloc

namespace {
constexpr uint32_t kSound = 0x802F26D4u;
constexpr uint32_t kPrevious = 0x4, kStatus = 0x58, kFirst = 0xC;        // CFile::CHandle, CFile
enum : uint32_t { kIdle = 0, kQueued = 1, kDone = 3, kFailed = 4 };
bool g_openingLayout = false;
constexpr uint32_t kOrdersNext = 0x8032F3D8u, kOrdersDone = 0x8032F3DCu, kOrderSize = 0x20, kOrders = 256;
bool g_obeying = false;          // the driver works through the orders right now

uint32_t Status(uint32_t file) { return ::Memory::Read32(file + kStatus); }

// For tests, WIICOMPILED_FILE_WAIT=busy: another open file always has the buffer; =hang: and the way out is off.
// Both leave the opening's sound as it is.
void GetInTheWay(uint32_t files, uint32_t wanted) {
    const uint32_t head = files + kFirst;
    auto& log = RT_LOG(RT_TAG_OS) << "files: waiting for";
    for (uint32_t f = wanted, i = 0; i < 24; ++i) if (const char c = char(::Memory::Read8(f + 0x60 + i)); c) log << c; else break;
    for (uint32_t f = ::Memory::Read32(head + kPrevious); f != head; f = ::Memory::Read32(f + kPrevious)) log << (f == wanted ? " *" : " ") << Status(f);
    log << std::endl;
    for (uint32_t f = ::Memory::Read32(head + kPrevious); f != head; f = ::Memory::Read32(f + kPrevious))
        if (f != wanted && Status(f) == kIdle) {
            ::Memory::Write32(f + kStatus, kDone);
            ::Memory::Write32(wanted + kStatus, kQueued);
            return;
        }
}
} // namespace

namespace FfccSoundFiles {
void LeaveOpening(CpuContext* ctx) {
    if (!g_openingLayout || std::getenv("WIICOMPILED_FILE_WAIT")) return;
    const CpuContext saved = *ctx;
    ctx->gpr[1] -= 0x400;
    ctx->gpr[3] = kSound;
    ctx->gpr[4] = 0;
    InvokeIndirectCpu(0x800C7A28u, ctx);
    *ctx = saved;
    RT_LOG(RT_TAG_AUDIO) << "sound memory given back after the opening" << std::endl;
}
} // namespace FfccSoundFiles

extern "C" void sync_completed_8001360c(CpuContext* ctx) {
    static const char* const test = std::getenv("WIICOMPILED_FILE_WAIT");
    const uint32_t files = ctx->gpr[3], wanted = ctx->gpr[4];
    if (test && Status(wanted) != kDone) GetInTheWay(files, wanted);
    while (Status(wanted) != kDone) {
        ctx->gpr[3] = files;
        func_800134F4(ctx);
        if (Status(wanted) != kQueued && Status(wanted) != kFailed) continue;
        ctx->gpr[3] = files;
        func_80013258(ctx);
        const uint32_t holder = ctx->gpr[3];
        if (!holder || holder == wanted || Status(holder) != kDone || (test && !std::strcmp(test, "hang"))) continue;
        RT_LOG(RT_TAG_OS) << "files: one waited for another that nobody would take; read again later" << std::endl;
        ctx->gpr[3] = files;
        ctx->gpr[4] = wanted;
        func_800137B0(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8001360C, sync_completed_8001360c, "sync_completed_8001360c");

extern "C" void sound_realloc_800c7a28(CpuContext* ctx) {
    g_openingLayout = ctx->gpr[4] != 0;
    RT_LOG(RT_TAG_AUDIO) << "sound memory: " << (g_openingLayout ? "the opening's layout" : "the usual layout") << std::endl;
    func_800C7A28(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800C7A28, sound_realloc_800c7a28, "sound_realloc_800c7a28");

extern "C" void sound_orders_801bdbd0(CpuContext* ctx) { if (g_obeying) return; g_obeying = true; func_801BDBD0(ctx); g_obeying = false; }
REGISTER_NATIVE_FUNCTION_AS(0x801BDBD0, sound_orders_801bdbd0, "sound_orders_801bdbd0");

extern "C" void sound_order_801bdb10(CpuContext* ctx) {
    const uint32_t waiting = (::Memory::Read32(kOrdersNext) - ::Memory::Read32(kOrdersDone)) / kOrderSize % kOrders;
    if (waiting >= kOrders / 2 && !g_obeying) {
        const CpuContext saved = *ctx;
        ctx->gpr[1] -= 0x400;
        sound_orders_801bdbd0(ctx);
        *ctx = saved;
    }
    func_801BDB10(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801BDB10, sound_order_801bdb10, "sound_order_801bdb10");

#endif // RECOMP_PROJECT_FFCC
