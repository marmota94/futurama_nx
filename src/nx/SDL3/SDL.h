// The SDL3 the kept upstream files see on the Switch (platform/sdl/SdlSoundBackend.cpp, MovieService.cpp): only the
// symbols they use, over libnx. SDL3 for the Switch is not public, and these files need ~20 calls.
//
// The clock and the delay are inline here; the audio calls are an audout output (nx/NxAudio.cpp): one playback
// device, 48 kHz, float samples from the stream's callback, which an audout thread pulls (nx/NxAudio.h).
#pragma once

#include <switch.h>

#include <cstdint>
#include <cstdlib>

#define SDLCALL

using SDL_InitFlags = uint32_t;
inline constexpr SDL_InitFlags SDL_INIT_AUDIO = 0x10;

using SDL_AudioDeviceID = uint32_t;
inline constexpr SDL_AudioDeviceID SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK = 0xFFFFFFFFu;

enum SDL_AudioFormat { SDL_AUDIO_F32 = 0x8120 };
struct SDL_AudioSpec {
    SDL_AudioFormat format;
    int channels;
    int freq;
};
struct SDL_AudioStream;
using SDL_AudioStreamCallback = void(SDLCALL*)(void* userdata, SDL_AudioStream* stream, int additional, int total);

#define SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES "SDL_AUDIO_DEVICE_SAMPLE_FRAMES"

inline uint64_t SDL_GetPerformanceCounter() { return armGetSystemTick(); }
inline uint64_t SDL_GetPerformanceFrequency() { return armGetSystemTickFreq(); }
inline void SDL_Delay(uint32_t ms) { svcSleepThread(int64_t(ms) * 1000000); }

inline void SDL_free(void* p) { std::free(p); }
inline bool SDL_SetHint(const char*, const char*) { return true; }   // (the device's buffer size is NxAudio's)

const char* SDL_GetError();
bool SDL_InitSubSystem(SDL_InitFlags flags);
void SDL_QuitSubSystem(SDL_InitFlags flags);
SDL_AudioDeviceID* SDL_GetAudioPlaybackDevices(int* count);
// Only F32 at 48 kHz with the device's channel count (2): anything else fails (SDL_GetError says why).
SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec* spec,
                                           SDL_AudioStreamCallback callback, void* userdata);
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream* stream);
// Only from the stream's callback (the audout thread), as SdlSoundBackend does.
bool SDL_PutAudioStreamData(SDL_AudioStream* stream, const void* data, int bytes);
// Stops the audout thread first: no callback runs after it returns.
void SDL_DestroyAudioStream(SDL_AudioStream* stream);
