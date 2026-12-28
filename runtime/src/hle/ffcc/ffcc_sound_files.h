#pragma once
struct CpuContext;
namespace FfccSoundFiles {
void LeaveOpening(CpuContext* ctx);     // gives the sound memory back if the opening still has it
}
