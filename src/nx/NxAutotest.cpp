// Scripted runs; see NxAutotest.h.
#include "nx/NxAutotest.h"

#include "engine/ni/ScreenCanvas.h"
#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <switch.h>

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
        } else if (!std::strcmp(cmd, "record") && std::sscanf(line, "%*s %u", &a) == 1) {
            recordSeconds_ = a;
        } else if ((!std::strcmp(cmd, "warp") || !std::strcmp(cmd, "cheat") || !std::strcmp(cmd, "scale") ||
                    !std::strcmp(cmd, "profile") || !std::strcmp(cmd, "profile_audio") || !std::strcmp(cmd, "gpuexp")) &&
                   std::sscanf(line, "%*s %u %f", &a, &x) == 2) {
            actions_.push_back({a, cmd, x});
        } else if (unsigned first = 0, last = 21; !std::strcmp(cmd, "bench") &&
                   std::sscanf(line, "%*s %u %u %u %u", &a, &c, &first, &last) >= 2) {
            Bench(a, c, first, last);
        } else if (unsigned first = 0, last = 21; !std::strcmp(cmd, "tour") &&
                   std::sscanf(line, "%*s %u %u %u %u", &a, &c, &first, &last) >= 2) {
            Tour(a, c, first, last);
        } else if (!std::strcmp(cmd, "shottag") && std::sscanf(line, "%*s %31s", arg) == 1) {
            shotTag_ = std::string(arg) + "_";
        } else if (!std::strcmp(cmd, "dspbench")) {
            dspBench_ = true;
        } else if ((!std::strcmp(cmd, "skipmovie") || !std::strcmp(cmd, "gpuprof")) && std::sscanf(line, "%*s %u", &a) == 1) {
            actions_.push_back({a, cmd, 0});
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
        } else if (!std::strcmp(cmd, "switch") && std::sscanf(line, "%*s %u %31s %u", &a, arg, &c) >= 2) {
            static const struct { const char* name; u64 bit; } kButtons[] = {
                {"A", HidNpadButton_A},         {"B", HidNpadButton_B},         {"X", HidNpadButton_X},
                {"Y", HidNpadButton_Y},         {"L", HidNpadButton_L},         {"R", HidNpadButton_R},
                {"ZL", HidNpadButton_ZL},       {"ZR", HidNpadButton_ZR},       {"PLUS", HidNpadButton_Plus},
                {"MINUS", HidNpadButton_Minus}, {"UP", HidNpadButton_Up},       {"DOWN", HidNpadButton_Down},
                {"LEFT", HidNpadButton_Left},   {"RIGHT", HidNpadButton_Right}};
            u64 bit = 0;
            for (const auto& b : kButtons)
                if (!std::strcmp(arg, b.name)) bit = b.bit;
            if (bit) raw_.push_back({a, c ? c : 6, bit});
            else Log("autotest line %u: unknown Switch button %s", n, arg);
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
    // scripted run is unattended, and a run that never quits keeps the Switch from everyone else. An explicit quit
    // may go up to 120000 frames (about 33 min at 60 fps: the soak tests).
    constexpr u32 kMaxFrames = 20000, kMaxQuit = 120000;
    if (!quit_ || quitFrame_ > kMaxQuit) {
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
        if (p.state.thumbRX || p.state.thumbRY) s.thumbRX = p.state.thumbRX, s.thumbRY = p.state.thumbRY;
    }
    return s;
}

void Autotest::Bench(u32 start, u32 frames, u32 first, u32 last) {
    frames = std::max(frames, 1200u);
    auto stick = [&](u32 at, f32 x, f32 y, u32 n) {
        Press p{at, n, {}};
        p.state.thumbLX = s16(x * 32767), p.state.thumbLY = s16(y * 32767);
        presses_.push_back(p);
    };
    auto press = [&](u32 at, u32 analog) {
        Press p{at, 6, {}};
        p.state.analog[analog] = 255;
        presses_.push_back(p);
    };
    for (u32 code = first; code <= last && code < 22; ++code) {
        const u32 t = start + (code - first) * frames;
        actions_.push_back({t - 30, "skipmovie", 0});   // (a warp is refused while a movie plays)
        actions_.push_back({t, "warp", f32(code)});
        // the level's intro movie, whenever the load ends; then health kept up
        for (u32 at = t + 300; at < t + frames - 60; at += 120) actions_.push_back({at, "skipmovie", 0});
        for (u32 at = t + 900; at < t + frames - 60; at += 600) actions_.push_back({at, "cheat", 0});
        actions_.push_back({t + 1200, "profile", f32(frames - 1300)});
        // walking a square with attacks (X) and jumps (A), as the M4 soak
        for (u32 at = t + 900; at + 400 < t + frames - 60; at += 400) {
            stick(at, 0, 1, 150), press(at + 170, 2), stick(at + 200, 1, 0, 60), press(at + 280, 0);
            stick(at + 300, 0, -1, 90), press(at + 390, 2);
        }
    }
    const u32 end = start + (last - first + 1) * frames;
    if (!quit_ || quitFrame_ < end) quit_ = true, quitFrame_ = end;
}

void Autotest::Tour(u32 start, u32 frames, u32 first, u32 last) {
    frames = std::max(frames, 600u);
    for (u32 code = first; code <= last && code < 22; ++code) {
        const u32 t = start + (code - first) * frames, shot = t + frames - 180;
        actions_.push_back({t - 30, "skipmovie", 0});   // (a warp is refused while a movie plays)
        actions_.push_back({t, "warp", f32(code)});
        // the level's intro movie, whenever the load ends; none after the first shot
        for (u32 at = t + 300; at + 30 < shot; at += 120) actions_.push_back({at, "skipmovie", 0});
        // (health kept up; none in the last 2 s before the shot: the cheat's flash tints the picture)
        for (u32 at = t + 400; at + 120 < shot; at += 300) actions_.push_back({at, "cheat", 0});
        char name[32];
        std::snprintf(name, sizeof name, "code%02u.tga", code);
        named_.push_back({shot, name});
        // the camera turned right with the right stick for a second, then the second shot
        Press p{shot + 30, 60, {}};
        p.state.thumbRX = 32767;
        presses_.push_back(p);
        std::snprintf(name, sizeof name, "code%02ub.tga", code);
        named_.push_back({t + frames - 60, name});
    }
}

std::vector<Autotest::Action> Autotest::Actions(u32 frame) const {
    std::vector<Action> due;
    for (const Action& a : actions_)
        if (a.frame == frame) due.push_back(a);
    return due;
}

u64 Autotest::RawInput(u32 frame) const {
    u64 bits = 0;
    for (const RawPress& p : raw_)
        if (frame >= p.frame && frame < p.frame + p.frames) bits |= p.buttons;
    return bits;
}

std::string Autotest::Screenshot(u32 frame) const {
    if (!active_) return {};
    for (const NamedShot& s : named_)
        if (s.frame == frame)   // (the canvas width in the name: the 16:9 and 4:3 tours kept side by side)
            return std::string(kHomeDir) + "/shots/" + shotTag_ + "w" + std::to_string(ni::ScreenCanvas::width) + "_" +
                   s.name;
    const bool due = std::find(shots_.begin(), shots_.end(), frame) != shots_.end() ||
                     (shotEvery_ && frame && frame % shotEvery_ == 0);
    if (!due) return {};
    char name[64];
    std::snprintf(name, sizeof name, "/shots/f%06u.tga", frame);
    return std::string(kHomeDir) + name;
}

}  // namespace fut::nx
