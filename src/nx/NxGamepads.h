// The controllers on the Switch (libnx pad), as platform/sdl/GamepadInput.h's Gamepads: the Xbox
// XINPUT_GAMEPAD-shaped state the ported pad logic (game/input/Pad.cpp) polls, ports 0-3.
//
// Port 0 is the handheld / first controller (P1); 1-3 are players 2-4. Face buttons (docs/PORTING_PLAN.md 3.1): the
// Switch layout by default (Switch A = Xbox A, the Nintendo confirm button), or positional (the Xbox's bottom button
// is the Switch's B) with ButtonLayout::Xbox. L / R are White / Black, ZL / ZR the triggers (digital: 0 or 255).
#pragma once

#include "core/Types.h"
#include "game/input/Pad.h"

#include <switch.h>

namespace fut::nx {

enum class ButtonLayout { Switch, Xbox };

class NxGamepads {
public:
    NxGamepads();
    void SetLayout(ButtonLayout layout) { layout_ = layout; }
    // Reads every port; connection changes are kept for TakeChanges. Port 0 always counts as connected (the game
    // opens it at App::Init, and handheld mode has no "connect" event).
    void Poll();
    bool TakeChanges(u32& insertions, u32& removals);
    const input::GamepadState* State(u32 port) const { return connected_[port] ? &states_[port] : nullptr; }
    // The raw Switch buttons of port 0 this poll (HidNpadButton_*): the port's own overlays and hotkeys.
    u64 Held() const { return held_; }
    u64 Down() const { return down_; }
    // Xbox motor speeds 0..65535 (left: low frequency, right: high frequency).
    void SetMotors(u32 port, u16 left, u16 right);
    // A scripted test's input for port 0 (NxAutotest): merged into the next Poll's state.
    void Inject(const input::GamepadState& s) { injected_ = s, inject_ = true; }
    // ... and raw Switch buttons for port 0 (HidNpadButton_*: what Held / Down report, the trainer's keys).
    void InjectRaw(u64 buttons) { injectedRaw_ = buttons; }

private:
    PadState pads_[4];
    input::GamepadState states_[4];
    bool connected_[4] = {};
    u32 insertions_ = 0, removals_ = 0;
    u64 held_ = 0, down_ = 0;
    ButtonLayout layout_ = ButtonLayout::Switch;
    input::GamepadState injected_;
    bool inject_ = false;
    u64 injectedRaw_ = 0, rawHeld_ = 0;
    HidVibrationDeviceHandle vibration_[4][2] = {};
    bool vibrationReady_[4] = {};
};

}  // namespace fut::nx
