// The controllers on the Switch; see NxGamepads.h.
#include "nx/NxGamepads.h"

#include "nx/NxLog.h"

#include <algorithm>

namespace fut::nx {

NxGamepads::NxGamepads() {
    padConfigureInput(4, HidNpadStyleSet_NpadStandard);
    padInitialize(&pads_[0], HidNpadIdType_No1, HidNpadIdType_Handheld);   // (P1: handheld or the first pad)
    for (u32 i = 1; i < 4; ++i) padInitialize(&pads_[i], HidNpadIdType(HidNpadIdType_No1 + i));
    connected_[0] = true;
}

void NxGamepads::Poll() {
    for (u32 port = 0; port < 4; ++port) {
        PadState& pad = pads_[port];
        padUpdate(&pad);
        const bool now = port == 0 || padIsConnected(&pad);
        if (now != connected_[port]) {
            (now ? insertions_ : removals_) |= 1u << port;
            connected_[port] = now;
            vibrationReady_[port] = false;
            Log("pad %u %s", port, now ? "connected" : "removed");
        }
        input::GamepadState s;
        const u64 b = padGetButtons(&pad);
        if (port == 0) {
            held_ = b | injectedRaw_;
            down_ = padGetButtonsDown(&pad) | (injectedRaw_ & ~rawHeld_);
            rawHeld_ = injectedRaw_;
            injectedRaw_ = 0;
        }
        auto bit = [&](u64 mask, u16 xbox) {
            if (b & mask) s.buttons |= xbox;
        };
        bit(HidNpadButton_Up, 0x01), bit(HidNpadButton_Down, 0x02), bit(HidNpadButton_Left, 0x04);
        bit(HidNpadButton_Right, 0x08), bit(HidNpadButton_Plus, 0x10), bit(HidNpadButton_Minus, 0x20);
        bit(HidNpadButton_StickL, 0x40), bit(HidNpadButton_StickR, 0x80);
        auto analog = [&](u64 mask) { return u8((b & mask) ? 255 : 0); };
        const bool swapped = layout_ == ButtonLayout::Xbox;   // (positional: the Xbox's bottom button is the Switch's B)
        s.analog[0] = analog(swapped ? HidNpadButton_B : HidNpadButton_A);   // A
        s.analog[1] = analog(swapped ? HidNpadButton_A : HidNpadButton_B);   // B
        s.analog[2] = analog(swapped ? HidNpadButton_Y : HidNpadButton_X);   // X
        s.analog[3] = analog(swapped ? HidNpadButton_X : HidNpadButton_Y);   // Y
        s.analog[4] = analog(HidNpadButton_R);        // Black
        s.analog[5] = analog(HidNpadButton_L);        // White
        s.analog[6] = analog(HidNpadButton_ZL);
        s.analog[7] = analog(HidNpadButton_ZR);
        // (libnx sticks: -32767..32767, Y positive up, as XInput)
        const HidAnalogStickState l = padGetStickPos(&pad, 0), r = padGetStickPos(&pad, 1);
        auto axis = [](s32 v) { return s16(std::clamp(v, -32768, 32767)); };
        s.thumbLX = axis(l.x), s.thumbLY = axis(l.y), s.thumbRX = axis(r.x), s.thumbRY = axis(r.y);
        if (port == 0 && inject_) {                   // (a scripted test's input on top of the real pad)
            s.buttons |= injected_.buttons;
            for (u32 i = 0; i < 8; ++i) s.analog[i] = std::max(s.analog[i], injected_.analog[i]);
            if (injected_.thumbLX || injected_.thumbLY) s.thumbLX = injected_.thumbLX, s.thumbLY = injected_.thumbLY;
            if (injected_.thumbRX || injected_.thumbRY) s.thumbRX = injected_.thumbRX, s.thumbRY = injected_.thumbRY;
            inject_ = false;
        }
        states_[port] = s;
    }
}

bool NxGamepads::TakeChanges(u32& insertions, u32& removals) {
    insertions = insertions_, removals = removals_;
    insertions_ = removals_ = 0;
    return insertions || removals;
}

void NxGamepads::SetMotors(u32 port, u16 left, u16 right) {
    if (port >= 4 || !connected_[port]) return;
    if (!vibrationReady_[port]) {
        const u32 style = padGetStyleSet(&pads_[port]);
        if (!style) return;
        const HidNpadIdType id = port == 0 && (style & HidNpadStyleTag_NpadHandheld) ? HidNpadIdType_Handheld
                                                                                     : HidNpadIdType(HidNpadIdType_No1 + port);
        if (R_FAILED(hidInitializeVibrationDevices(vibration_[port], 2, id, HidNpadStyleTag(style & -style)))) return;
        vibrationReady_[port] = true;
    }
    // the Xbox's two motors as the HD rumble's two bands (L: no measured match; the frequencies are the usual ones)
    HidVibrationValue v[2];
    for (auto& x : v) {
        x.amp_low = f32(left) / 65535.0f, x.freq_low = 160.0f;
        x.amp_high = f32(right) / 65535.0f, x.freq_high = 320.0f;
    }
    hidSendVibrationValues(vibration_[port], v, 2);
}

}  // namespace fut::nx
