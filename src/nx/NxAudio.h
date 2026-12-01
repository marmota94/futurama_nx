// The sound output (docs/PORTING_PLAN.md M4): audout behind the SDL3 shim's audio stream (SDL3/SDL.h), so the
// upstream SdlSoundBackend runs unchanged. A thread on core 2 keeps kBuffers buffers of kBufferFrames frames queued
// (48 kHz stereo s16): each one is filled by the stream's callback (the backend's VP / GP DSP mix, float), clamped to
// s16. An underrun is a moment with no buffer left queued (the output went silent): counted, logged.
#pragma once

#include "core/Types.h"

#include <switch.h>

#include <string>

namespace fut::nx {

inline constexpr u32 kAudioBufferFrames = 256;   // 5.3 ms
inline constexpr u32 kAudioBuffers = 4;          // queued: 21 ms of latency

struct AudioStats {
    bool running = false;
    u64 buffers = 0;                              // filled since the start
    u32 underruns = 0;
    double mixMs = 0;                             // the callback's time per buffer, average over the last second
    double mixMaxMs = 0;                          // and the longest one in it
    double load = 0;                              // mixMs / the buffer's length (over 1: the mix cannot keep up)
};

AudioStats GetAudioStats();
// The mix thread (the profiler's other target: autotest `profile_audio`); INVALID_HANDLE before the output starts.
Handle AudioThreadHandle();

// Test support: the output's first `seconds` (from the call) kept in memory as it goes to audout, then written as a
// 48 kHz s16 WAV by AudioRecordSave (on the main thread, at the end: no SD card writes on the audio thread).
void AudioRecordStart(double seconds);
bool AudioRecordSave(const std::string& path);

}  // namespace fut::nx
