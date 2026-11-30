// The SDL3 the kept upstream files see on the Switch (platform/sdl/SdlSoundBackend.cpp, MovieService.cpp): only the
// symbols they use, over libnx. SDL3 for the Switch is not public, and these files need ~20 calls.
//
// M1: the clock and the delay are real; audio is absent (SDL_InitSubSystem(SDL_INIT_AUDIO) fails, so the sound
// backend runs offline and the game logic still sees its voices end). M4 puts an audout output behind
// SDL_OpenAudioDeviceStream.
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

inline const char* SDL_GetError() { return "no audio output yet (M4)"; }
inline void SDL_free(void* p) { std::free(p); }
inline bool SDL_SetHint(const char*, const char*) { return true; }

inline bool SDL_InitSubSystem(SDL_InitFlags) { return false; }
inline void SDL_QuitSubSystem(SDL_InitFlags) {}
inline SDL_AudioDeviceID* SDL_GetAudioPlaybackDevices(int* count) {
    if (count) *count = 0;
    return nullptr;
}
inline SDL_AudioStream* SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec*, SDL_AudioStreamCallback,
                                                  void*) {
    return nullptr;
}
inline bool SDL_ResumeAudioStreamDevice(SDL_AudioStream*) { return false; }
inline bool SDL_PutAudioStreamData(SDL_AudioStream*, const void*, int) { return false; }
inline void SDL_DestroyAudioStream(SDL_AudioStream*) {}
