// Scripted runs with nobody at the Switch: sdmc:/switch/futurama_nx/autotest.txt, one command per line, frames
// counted from the first game frame. Absent: an ordinary run.
//   shot <frame>                    screenshot to shots/f<frame>.tga (DkDevice::RequestScreenshot)
//   shot_every <frames>             a screenshot every <frames> frames
//   press <frame> <button> [<n>]    hold an Xbox button on port 0 for n frames (default 6): A B X Y BLACK WHITE LT RT
//                                   START BACK UP DOWN LEFT RIGHT
//   stick <frame> <x> <y> [<n>]     the left stick at (x, y) in -1..1 for n frames (default 30)
//   switch <frame> <button> [<n>]   hold a Switch button (A B X Y L R ZL ZR PLUS MINUS UP DOWN LEFT RIGHT) for n
//                                   frames (default 6): the port's own keys (the trainer), not the game's pad
//   quit <frame>                    the game quits (the log and the screenshots are complete)
//   record <seconds>                the sound output's first <seconds> from the start to audio.wav (NxAudio.h)
//   warp <frame> <code>             the trainer's level warp to level code 0-21 (NxTrainer.h)
//   cheat <frame> <n>               the trainer's cheat n: 0 health, 1 ammo, 2 lives, 3 charge, 4 invulnerable, ...
//   skipmovie <frame>               the trainer's skip movie (when one plays)
//   scale <frame> <factor>          the render scale (DkDevice::SetRenderScale; 0 = auto)
//   shottag <tag>                   the tour's screenshots named shots/<tag>_w<W>_code<NN>.tga (two builds' tours
//                                   kept side by side)
//   gpuexp <frame> <mode>           a GPU cost experiment (DkDevice::SetExperiment: 1 every draw with clear.frag)
//   gpuprof <frame>                 the next frame profiled on the GPU, per draw (DkDevice::RequestGpuProfile)
//   profile <frame> <frames>        the main thread sampled for <frames> frames (NxProfiler.h), then reported
//   profile_audio <frame> <frames>  the same for the audio mix thread (core 2) instead of the main thread
//   dspbench                        before the game starts: src/nx/NxDspBench.h (the DSP interpreter's output hashes
//                                   and time per frame) to the log
//   bench <frame> <frames> [<first> <last>]   the level tour (M5's measurement): from <frame>, every level code
//                                   first..last (default 0..21) in turn for <frames> frames each: the warp, its
//                                   intro movie skipped, then walking and attacking with health refilled; each
//                                   level profiled from 1200 frames after its warp
//   tour <frame> <frames> [<first> <last>]   the screenshot tour (M6's edges): the same warps and movie skips as bench
//                                   (<frames> at least 600), standing still: shots/w<W>_code<NN>.tga (W: the canvas
//                                   width) 180 frames before the level's end, then the right stick turns the camera
//                                   and shots/w<W>_code<NN>b.tga 60 frames before it; the quit is the script's own
// Lines starting with # are comments.
//
// The same script can come as a program argument (tools/deploy.sh --autotest, sent with the build: no file copy
// needed while the game runs): autotest=<commands separated by ",", arguments by ":">, e.g.
// autotest=shot_every:120,press:600:START,quit:1800. The argument wins over the file.
#pragma once

#include "core/Types.h"
#include "game/input/Pad.h"

#include <string>
#include <vector>

namespace fut::nx {

class Autotest {
public:
    bool Load(const std::string& path);              // false: no script (an ordinary run)
    void LoadText(const std::string& script);         // the commands, one per line
    bool Active() const { return active_; }
    // This frame's scripted input (nothing pressed when none), screenshot (empty: none) and quit request.
    input::GamepadState Input(u32 frame) const;
    std::string Screenshot(u32 frame) const;
    u64 RawInput(u32 frame) const;                    // (HidNpadButton_* bits)
    bool Quit(u32 frame) const { return active_ && quit_ && frame >= quitFrame_; }
    u32 RecordSeconds() const { return recordSeconds_; }   // (0: none)
    bool DspBench() const { return dspBench_; }
    // The trainer / device actions due this frame (warp, cheat, skipmovie, scale), in script order.
    struct Action {
        u32 frame;
        std::string command;
        f32 value;
    };
    std::vector<Action> Actions(u32 frame) const;

private:
    struct Press {
        u32 frame, frames;
        input::GamepadState state;
    };
    bool active_ = false, quit_ = false;
    u32 quitFrame_ = 0, shotEvery_ = 0, recordSeconds_ = 0;
    bool dspBench_ = false;
    std::string shotTag_;                             // (shottag: the tour shots' name prefix)
    std::vector<u32> shots_;
    struct NamedShot {
        u32 frame;
        std::string name;
    };
    std::vector<NamedShot> named_;                    // (the tour's, under shots/)
    std::vector<Press> presses_;
    struct RawPress {
        u32 frame, frames;
        u64 buttons;
    };
    std::vector<RawPress> raw_;
    std::vector<Action> actions_;
    void Bench(u32 start, u32 frames, u32 first, u32 last);
    void Tour(u32 start, u32 frames, u32 first, u32 last);
};

}  // namespace fut::nx
