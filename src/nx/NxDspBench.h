// The GP / EP path (base/src/audio/dsp) on deterministic input, for changes to the DSP56300 interpreter: the same run
// on the Switch (autotest `dspbench`) and on the PC (tools/dsp_bench.cpp). A hash of every output sample and the time
// per 32-sample frame; a change that keeps the hashes keeps the sound bit for bit.
// Two modes: the game's (effects 2-8 skipped, FX-send bins silent) and the full chain with every bin driven.
#pragma once

#include "audio/dsp/AudioDsp.h"

#include <chrono>
#include <string>
#include <vector>

namespace fut::nx {

inline bool DspBenchRun(const std::vector<u8>& dsstdfx, const std::vector<u8>& xbe, bool game, u64& hash,
                        double& usPerFrame, std::string& error) {
    audio::dsp::AudioDsp dsp;
    if (!dsp.Init(dsstdfx, xbe, &error)) return false;
    dsp.SetSkipIdleEffects(game);
    u64 seed = 0x2545F4914F6CDD1Dull;
    auto next = [&seed] { return u32((seed = seed * 6364136223846793005ull + 1442695040888963407ull) >> 33); };
    std::vector<s32> data(32 * 32);
    const s32* bins[32];
    audio::dsp::AudioDsp::Frame out;
    hash = 0xCBF29CE484222325ull;
    constexpr u32 kFrames = 30000;               // 20 s: silence, sound of varying loudness (full scale included), a tail
    const auto t0 = std::chrono::steady_clock::now();
    for (u32 f = 0; f < kFrames; ++f) {
        const bool loud = f >= 1500 && f < 27000;
        const u32 shift = 1 + (f / 700) % 12;    // (amplitude 2^23 >> shift: 1 is full scale)
        for (u32 b = 0; b < 32; ++b) {
            const bool driven = loud && (b <= 10 || !game) && ((f / 300 + b) % 5 != 0);
            bins[b] = driven ? &data[b * 32] : nullptr;
            if (driven)
                for (u32 i = 0; i < 32; ++i) data[b * 32 + i] = (s32(next() << 8) >> 8) >> shift;
        }
        if (!dsp.ProcessFrame(bins, out)) {
            error = "frame " + std::to_string(f) + ": " + dsp.Gp().Error();
            return false;
        }
        const u8* p = reinterpret_cast<const u8*>(&out);
        for (size_t i = 0; i < sizeof out; ++i) hash = (hash ^ p[i]) * 0x100000001B3ull;
    }
    usPerFrame = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kFrames;
    return true;
}

}  // namespace fut::nx
