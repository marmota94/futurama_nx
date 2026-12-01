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

private:
    struct Press {
        u32 frame, frames;
        input::GamepadState state;
    };
    bool active_ = false, quit_ = false;
    u32 quitFrame_ = 0, shotEvery_ = 0, recordSeconds_ = 0;
    std::vector<u32> shots_;
    std::vector<Press> presses_;
    struct RawPress {
        u32 frame, frames;
        u64 buttons;
    };
    std::vector<RawPress> raw_;
};

}  // namespace fut::nx
