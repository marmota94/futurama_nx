// The dev tool / trainer (docs/PORTING_PLAN.md M3): an overlay menu drawn by the deko3d backend over the game's
// image (DkDevice::Overlay*), with the game paused while it is open (no App::Frame calls, no pad input to the game).
// Hold - and press R to open or close it (B closes it too).
//
// Every cheat goes through the game's own code: CheatRecorder::Apply (game/app/CheatCodes.h), the function its pad
// combos call, so no game state is poked and no game logic changes.
//   Cheats   health, ammo, lives, charge, invulnerability, the extras' unlock-all, skip intermissions
//   Levels   the 22 level codes (a warp: from the front end or a level; not while a movie plays)
//   Dev      perf overlay, pause (ZR steps one frame), speed 1 / 1/2 / 1/4, wireframe, render scale, aspect 16:9 /
//            4:3 (saved to config.ini: NxConfig.h; the next start's), skip movie, screenshot, the log's last lines
// The perf overlay (top-left corner, also with the menu closed): fps, frame / game / GPU ms, draws per frame, memory.
#pragma once

#include "core/Types.h"

#include <string>
#include <vector>

namespace fut::game::app {
class App;
}

namespace fut::nx {

class DkDevice;
class NxGamepads;

// What the main loop does with the game this frame (the trainer's dev options).
struct GameControl {
    bool paused = false;                              // (the menu open, or Dev > pause)
    bool step = false;                                // run one frame while paused (ZR)
    double speed = 1.0;                               // the game clock's rate: 1, 0.5, 0.25
};

class Trainer {
public:
    explicit Trainer(game::app::App& app, DkDevice& device);
    // Once per loop iteration, after the pads are polled: the menu's input, the control for the frame.
    GameControl Update(const NxGamepads& pads);
    // The overlay for this frame (the menu when open, the perf overlay when on): before the frame's Swap / Present.
    void Draw();
    bool Open() const { return open_; }
    // The main loop's timings for the perf overlay (one frame: all of it and App::Frame's part, seconds).
    void Timings(double frame, double game, u32 draws) { frameTime_ = frame, gameTime_ = game, draws_ = draws; }
    // The menu's entries without the menu (scripted runs: NxAutotest.h): level code 0-21, cheat 0-6, skip movie.
    void Warp(int code);
    void Cheat(int cheat);
    void SkipMovie();

private:
    struct Item {
        std::string label;
        int action;                                   // the page's own numbering
    };
    void Activate(int page, int action, int delta);
    std::string Value(int page, int action) const;
    std::vector<Item> Items(int page) const;
    void DrawMenu();
    void DrawPerf();

    game::app::App& app_;
    DkDevice& device_;
    bool open_ = false;
    int page_ = 0, selection_[3] = {}, scroll_[3] = {};
    bool perf_ = false, paused_ = false;
    int speed_ = 0, scale_ = 0;
    std::string aspect_;                              // (config.ini's aspect: what the next start uses)
    std::string message_;
    double messageUntil_ = 0;
    std::vector<std::string> levels_;                 // the level codes' level names ("1-1" ...)
    double frameTime_ = 0, gameTime_ = 0, fpsTime_ = 0, fps_ = 0;
    u32 draws_ = 0, fpsFrames_ = 0;
    u64 fpsStart_ = 0;
    void Message(const std::string& text);
};

}  // namespace fut::nx
