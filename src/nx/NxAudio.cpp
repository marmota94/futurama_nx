// The SDL3 shim's audio (SDL3/SDL.h) over audout; see NxAudio.h.
#include "nx/NxAudio.h"

#include "nx/NxLog.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

struct SDL_AudioStream {
    SDL_AudioStreamCallback callback = nullptr;
    void* userdata = nullptr;
    u32 channels = 2;
    std::vector<float> pending;                   // put by the callback, not yet in an audout buffer
    AudioOutBuffer buffers[fut::nx::kAudioBuffers] = {};
    s16* memory = nullptr;                        // the buffers' samples (0x1000 aligned, as audout needs)
    Thread thread = {};
    bool started = false;
    std::atomic<bool> running{false};
};

namespace fut::nx {
namespace {

const char* lastError = "";
bool audoutUp = false;
Handle mixThread = INVALID_HANDLE;

std::mutex statsLock;
AudioStats stats;                                 // (published once a second)
double windowMs = 0, windowMax = 0;
u32 windowBuffers = 0;
u64 windowStart = 0;

std::mutex recordLock;
std::vector<s16> record;                          // (capacity: the samples to keep)
std::atomic<bool> recording{false};

double Ms(u64 ticks) { return double(ticks) * 1000.0 / double(armGetSystemTickFreq()); }

// One audout buffer from the stream: the callback is asked for what `pending` lacks, then the floats become s16.
void Fill(SDL_AudioStream& s, AudioOutBuffer& b) {
    const size_t want = size_t(kAudioBufferFrames) * s.channels;
    const u64 t0 = armGetSystemTick();
    if (s.pending.size() < want) {
        const int bytes = int((want - s.pending.size()) * sizeof(float));
        s.callback(s.userdata, &s, bytes, bytes);
    }
    const u64 t1 = armGetSystemTick();
    s16* out = static_cast<s16*>(b.buffer);
    const size_t have = std::min(want, s.pending.size());
    for (size_t i = 0; i < have; ++i) {
        const float v = s.pending[i] * 32768.0f;
        out[i] = s16(std::lrintf(std::clamp(v, -32768.0f, 32767.0f)));
    }
    std::fill(out + have, out + want, s16(0));    // (the callback gave less: silence, not old samples)
    s.pending.erase(s.pending.begin(), s.pending.begin() + std::ptrdiff_t(have));
    if (recording) {
        std::lock_guard g(recordLock);
        const size_t n = std::min(want, record.capacity() - record.size());
        record.insert(record.end(), out, out + n);
        if (record.size() == record.capacity()) recording = false;
    }
    b.data_size = want * sizeof(s16);
    b.data_offset = 0;

    const double ms = Ms(t1 - t0);
    windowMs += ms, windowMax = std::max(windowMax, ms), ++windowBuffers;
    std::lock_guard g(statsLock);
    ++stats.buffers;
    if (Ms(t1 - windowStart) >= 1000.0) {
        stats.mixMs = windowMs / std::max(windowBuffers, 1u);
        stats.mixMaxMs = windowMax;
        stats.load = stats.mixMs / (double(kAudioBufferFrames) * 1000.0 / 48000.0);
        windowMs = windowMax = 0, windowBuffers = 0, windowStart = t1;
    }
}

void Run(void* arg) {
    SDL_AudioStream& s = *static_cast<SDL_AudioStream*>(arg);
    u32 queued = 0;
    for (AudioOutBuffer& b : s.buffers) {
        Fill(s, b);
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&b))) ++queued;
    }
    while (s.running.load(std::memory_order_relaxed)) {
        AudioOutBuffer* released = nullptr;
        u32 count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100'000'000)) || !count || !released) continue;
        // (one buffer per call: the others the wait saw finished come from GetReleased, without waiting)
        while (released && count) {
            if (queued) --queued;
            if (!queued) {
                u32 n;
                {
                    std::lock_guard g(statsLock);
                    n = ++stats.underruns;
                }
                Log("audio: underrun %u (no buffer queued)", n);
            }
            Fill(s, *released);
            if (R_SUCCEEDED(audoutAppendAudioOutBuffer(released))) ++queued;
            released = nullptr, count = 0;
            if (R_FAILED(audoutGetReleasedAudioOutBuffer(&released, &count))) break;
        }
    }
}

}  // namespace

Handle AudioThreadHandle() { return mixThread; }

AudioStats GetAudioStats() {
    std::lock_guard g(statsLock);
    return stats;
}

void AudioRecordStart(double seconds) {
    std::lock_guard g(recordLock);
    record.clear();
    record.shrink_to_fit();
    record.reserve(size_t(seconds * 48000.0) * 2);
    recording = true;
    Log("audio: recording %.0f s of the output", seconds);
}

bool AudioRecordSave(const std::string& path) {
    std::lock_guard g(recordLock);
    recording = false;
    if (record.empty()) return false;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const u32 data = u32(record.size() * sizeof(s16));
    auto u32le = [&](u32 v) { std::fwrite(&v, 4, 1, f); };
    auto u16le = [&](u16 v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f), u32le(36 + data), std::fwrite("WAVEfmt ", 1, 8, f);
    u32le(16), u16le(1), u16le(2), u32le(48000), u32le(48000 * 4), u16le(4), u16le(16);
    std::fwrite("data", 1, 4, f), u32le(data);
    const bool ok = std::fwrite(record.data(), 1, data, f) == data;
    std::fclose(f);
    Log("audio: %.1f s of the output written to %s", double(record.size()) / 96000.0, path.c_str());
    return ok;
}

}  // namespace fut::nx

using namespace fut::nx;

const char* SDL_GetError() { return lastError; }

bool SDL_InitSubSystem(SDL_InitFlags flags) {
    if (!(flags & SDL_INIT_AUDIO)) return true;
    if (audoutUp) return true;
    if (R_FAILED(audoutInitialize())) {
        lastError = "audoutInitialize failed";
        return false;
    }
    audoutUp = true;
    Log("audio: audout %u Hz, %u channels, PCM format %d", audoutGetSampleRate(), audoutGetChannelCount(),
        int(audoutGetPcmFormat()));
    return true;
}

void SDL_QuitSubSystem(SDL_InitFlags flags) {
    if (!(flags & SDL_INIT_AUDIO) || !audoutUp) return;
    audoutExit();
    audoutUp = false;
}

SDL_AudioDeviceID* SDL_GetAudioPlaybackDevices(int* count) {
    if (count) *count = audoutUp ? 1 : 0;
    if (!audoutUp) return nullptr;
    auto* ids = static_cast<SDL_AudioDeviceID*>(std::malloc(sizeof(SDL_AudioDeviceID)));
    if (ids) *ids = 1;
    return ids;
}

SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec* spec,
                                           SDL_AudioStreamCallback callback, void* userdata) {
    if (!audoutUp) {
        lastError = "audio not initialised";
        return nullptr;
    }
    if (!spec || !callback || spec->format != SDL_AUDIO_F32 || spec->freq != int(audoutGetSampleRate()) ||
        spec->channels != int(audoutGetChannelCount()) || audoutGetPcmFormat() != PcmFormat_Int16) {
        lastError = "only F32, 48 kHz, stereo, through an s16 audout";
        return nullptr;
    }
    auto* s = new SDL_AudioStream;
    s->callback = callback, s->userdata = userdata, s->channels = u32(spec->channels);
    const size_t bytes = (size_t(kAudioBufferFrames) * s->channels * sizeof(s16) + 0xFFF) & ~size_t(0xFFF);
    s->memory = static_cast<s16*>(std::aligned_alloc(0x1000, bytes * kAudioBuffers));
    if (!s->memory) {
        delete s;
        lastError = "no memory for the audout buffers";
        return nullptr;
    }
    std::memset(s->memory, 0, bytes * kAudioBuffers);
    for (u32 i = 0; i < kAudioBuffers; ++i) {
        AudioOutBuffer& b = s->buffers[i];
        b.buffer = reinterpret_cast<u8*>(s->memory) + i * bytes;
        b.buffer_size = bytes;
    }
    s->pending.reserve(size_t(kAudioBufferFrames) * s->channels * 2);
    return s;
}

bool SDL_ResumeAudioStreamDevice(SDL_AudioStream* s) {
    if (!s) return false;
    if (s->started) return true;
    if (R_FAILED(audoutStartAudioOut())) {
        lastError = "audoutStartAudioOut failed";
        return false;
    }
    s->running = true;
    windowStart = armGetSystemTick();
    // core 2 (the game's main thread runs on core 0), above the main thread's priority 0x2C
    if (R_FAILED(threadCreate(&s->thread, Run, s, nullptr, 0x40000, 0x2B, 2)) || R_FAILED(threadStart(&s->thread))) {
        s->running = false;
        audoutStopAudioOut();
        lastError = "the audout thread did not start";
        return false;
    }
    s->started = true;
    mixThread = s->thread.handle;
    {
        std::lock_guard g(statsLock);
        stats.running = true;
    }
    Log("audio: output started (%u buffers of %u frames)", kAudioBuffers, kAudioBufferFrames);
    return true;
}

bool SDL_PutAudioStreamData(SDL_AudioStream* s, const void* data, int bytes) {
    if (!s || !data || bytes <= 0) return false;
    const float* f = static_cast<const float*>(data);
    s->pending.insert(s->pending.end(), f, f + size_t(bytes) / sizeof(float));
    return true;
}

void SDL_DestroyAudioStream(SDL_AudioStream* s) {
    if (!s) return;
    if (s->started) {
        s->running = false;
        threadWaitForExit(&s->thread);
        threadClose(&s->thread);
        audoutStopAudioOut();
        std::lock_guard g(statsLock);
        stats.running = false;
    }
    std::free(s->memory);
    delete s;
}
