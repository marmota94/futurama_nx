// A sampling profiler for the main thread (M5's measurements, with nobody at the Switch): a thread on core 1 pauses
// the main thread about every millisecond, reads its PC (svcGetThreadContext3) and lets it run on. The samples are
// counted per 64-byte block of code; ProfilerReport logs the busiest blocks as offsets from the .nro's start
// ("prof <label>: +<offset>:<count> ..."), which tools/profile_report.py resolves with addr2line on the build's .elf.
#pragma once

#include "core/Types.h"

#include <switch.h>

namespace fut::nx {

void ProfilerInit();                                  // on the main thread: the thread to sample
void ProfilerTarget(Handle thread);                   // another thread instead (the audio mix), until the next call
void ProfilerStart();                                 // (samples from now; the counts of the last report cleared)
void ProfilerStop();
void ProfilerReport(const char* label, u32 blocks);   // the `blocks` busiest blocks to the log
// The frame's end (the main loop): a slow frame's samples are also counted apart, reported as "<label>-slow".
void ProfilerFrame(bool slow);
// Before the app quits: the sampling thread ended (a thread left running when hbl loads the next .nro into the same
// process runs on in unmapped code: an instruction abort).
void ProfilerShutdown();

}  // namespace fut::nx
