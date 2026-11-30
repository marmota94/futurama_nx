// Scripted runs; see NxAutotest.h.
#include "nx/NxAutotest.h"

#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace fut::nx {

bool Autotest::Load(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    std::string script;
    char buffer[256];
    while (std::fgets(buffer, sizeof buffer, f)) script += buffer;
    std::fclose(f);
    LoadText(script);
    return true;
}

void Autotest::LoadText(const std::string& script) {
    active_ = true;
    u32 n = 0;
    for (size_t at = 0; at < script.size();) {
        size_t end = script.find('\n', at);
        if (end == std::string::npos) end = script.size();
        const std::string text = script.substr(at, end - at);
        const char* line = text.c_str();
        at = end + 1;
        ++n;
        char cmd[32] = {}, arg[32] = {};
        unsigned a = 0, c = 0;
        float x = 0, y = 0;
        if (line[0] == '#' || std::sscanf(line, "%31s", cmd) != 1) continue;
        if (!std::strcmp(cmd, "shot") && std::sscanf(line, "%*s %u", &a) == 1) {
            shots_.push_back(a);
        } else if (!std::strcmp(cmd, "shot_every") && std::sscanf(line, "%*s %u", &a) == 1) {
            shotEvery_ = a;
        } else if (!std::strcmp(cmd, "quit") && std::sscanf(line, "%*s %u", &a) == 1) {
            quit_ = true, quitFrame_ = a;
        } else if (!std::strcmp(cmd, "press") && std::sscanf(line, "%*s %u %31s %u", &a, arg, &c) >= 2) {
            Press p{a, c ? c : 6, {}};
            static const char* analog[8] = {"A", "B", "X", "Y", "BLACK", "WHITE", "LT", "RT"};
            static const char* digital[6] = {"UP", "DOWN", "LEFT", "RIGHT", "START", "BACK"};
            bool known = false;
            for (u32 i = 0; i < 8; ++i)
                if (!std::strcmp(arg, analog[i])) p.state.analog[i] = 255, known = true;
            for (u32 i = 0; i < 6; ++i)
                if (!std::strcmp(arg, digital[i])) p.state.buttons = u16(1u << i), known = true;
            if (known) presses_.push_back(p);
            else Log("autotest line %u: unknown button %s", n, arg);
        } else if (!std::strcmp(cmd, "stick") && std::sscanf(line, "%*s %u %f %f %u", &a, &x, &y, &c) >= 3) {
            Press p{a, c ? c : 30, {}};
            p.state.thumbLX = s16(std::clamp(x, -1.0f, 1.0f) * 32767);
            p.state.thumbLY = s16(std::clamp(y, -1.0f, 1.0f) * 32767);
            presses_.push_back(p);
        } else {
            Log("autotest line %u not understood: %s", n, line);
        }
    }
    // a script always ends: without a quit line (or with one lost), 20000 frames (about 15 min at 20 fps) - a
    // scripted run is unattended, and a run that never quits keeps the Switch from everyone else
    constexpr u32 kMaxFrames = 20000;
    if (!quit_ || quitFrame_ > kMaxFrames) {
        Log("autotest: quit %s, capped at frame %u", quit_ ? "too late" : "missing", kMaxFrames);
        quit_ = true, quitFrame_ = kMaxFrames;
    }
    Log("autotest: %zu presses, %zu shots, every %u, quit at %u", presses_.size(), shots_.size(), shotEvery_,
        quitFrame_);
}

input::GamepadState Autotest::Input(u32 frame) const {
    input::GamepadState s;
    for (const Press& p : presses_) {
        if (frame < p.frame || frame >= p.frame + p.frames) continue;
        s.buttons |= p.state.buttons;
        for (u32 i = 0; i < 8; ++i) s.analog[i] = std::max(s.analog[i], p.state.analog[i]);
        if (p.state.thumbLX || p.state.thumbLY) s.thumbLX = p.state.thumbLX, s.thumbLY = p.state.thumbLY;
    }
    return s;
}

std::string Autotest::Screenshot(u32 frame) const {
    if (!active_) return {};
    const bool due = std::find(shots_.begin(), shots_.end(), frame) != shots_.end() ||
                     (shotEvery_ && frame && frame % shotEvery_ == 0);
    if (!due) return {};
    char name[64];
    std::snprintf(name, sizeof name, "/shots/f%06u.tga", frame);
    return std::string(kHomeDir) + name;
}

}  // namespace fut::nx
