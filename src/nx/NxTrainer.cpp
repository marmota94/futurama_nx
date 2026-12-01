// The dev tool / trainer; see NxTrainer.h.
#include "nx/NxTrainer.h"

#include "core/XbeImage.h"
#include "game/app/App.h"
#include "game/app/CheatCodes.h"
#include "game/app/Extras.h"
#include "game/level/LevelData.h"
#include "game/object/Character.h"
#include "nx/DkDevice.h"
#include "nx/NxAudio.h"
#include "nx/NxConfig.h"
#include "nx/NxGamepads.h"
#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <switch.h>

#include <malloc.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>

namespace fut::nx {
namespace {

enum Page { kCheats, kLevels, kDev, kPages };
const char* const kPageNames[kPages] = {"Cheats", "Levels", "Dev"};
enum Cheat { kHealth, kAmmo, kLives, kCharge, kInvulnerable, kExtras, kSkipIntermissions };
enum Dev { kPerf, kPause, kSpeed, kWireframe, kScale, kAspect, kSkipMovie, kScreenshot };
const double kSpeeds[] = {1.0, 0.5, 0.25};
const char* const kSpeedNames[] = {"1", "1/2", "1/4"};
const double kScales[] = {0.0, 1.0, 1.5, 2.0};
const char* const kScaleNames[] = {"auto", "1x", "1.5x", "2x"};
const char* const kAspects[] = {"16:9", "4:3"};

constexpr u32 kLevelTextTable = 0x002D615C;           // (game/app/CheatCodes.cpp: the level codes' carry texts)
constexpr u32 kLevelCodes = 22;
constexpr u32 kFirstCheatCode = 22;                   // codes 22-28: health, ammo, lives, charge, invulnerable, ...
constexpr f32 kInvulnerableHealth = 55555.0f;         // (CheatRecorder::Apply: the health of an invulnerable player)

double Now() { return double(armGetSystemTick()) / double(armGetSystemTickFreq()); }

// colours (0xRRGGBBAA)
constexpr u32 kPanel = 0x0B1020E8, kTab = 0x1E2A44FF, kTabOn = 0xFFB547FF, kText = 0xE8ECF4FF, kDim = 0x8C96AAFF,
              kHighlight = 0x2E4A7AFF, kGood = 0x7CE08AFF, kBad = 0xFF7A7AFF;

}  // namespace

Trainer::Trainer(game::app::App& app, DkDevice& device) : app_(app), device_(device) {
    // the level codes' names: their carry text's "Level=Level1-1" line
    const xbe::XbeImage& image = xbe::GameImage();
    for (u32 i = 0; i < kLevelCodes; ++i) {
        const char* text = image.StringAt(kLevelTextTable + 8 * i);
        const char* at = text ? std::strstr(text, "Level=Level") : nullptr;
        std::string name = "code " + std::to_string(i);
        if (at) {
            name = "Level ";
            for (at += 11; *at && *at != '\n' && *at != '\r'; ++at) name += *at;
        }
        levels_.push_back(name);
    }
    Config config;
    config.Load();
    aspect_ = config.Get("aspect", kDefaultAspect);
}

void Trainer::Message(const std::string& text) {
    message_ = text;
    messageUntil_ = Now() + 3.0;
    Log("trainer: %s", text.c_str());
}

std::vector<Trainer::Item> Trainer::Items(int page) const {
    switch (page) {
    case kCheats:
        return {{"Health 100", kHealth},           {"Ammo 999", kAmmo},
                {"Lives +5", kLives},              {"Charge", kCharge},
                {"Invulnerable", kInvulnerable},   {"Unlock all extras", kExtras},
                {"Skip intermissions", kSkipIntermissions}};
    case kLevels: {
        std::vector<Item> items;
        for (u32 i = 0; i < levels_.size(); ++i) items.push_back({levels_[i], int(i)});
        return items;
    }
    default:
        return {{"Perf overlay", kPerf},   {"Pause (ZR: one frame)", kPause}, {"Speed", kSpeed},
                {"Wireframe", kWireframe}, {"Render scale", kScale},           {"Aspect (on restart)", kAspect},
                {"Skip movie", kSkipMovie}, {"Screenshot", kScreenshot}};
    }
}

std::string Trainer::Value(int page, int action) const {
    auto onOff = [](bool on) { return std::string(on ? "on" : "off"); };
    if (page == kCheats) {
        const game::LevelData* level = app_.CurrentLevel();
        switch (action) {
        case kInvulnerable:
            if (!level || !level->player) return "-";
            return onOff(level->player->health == kInvulnerableHealth);
        case kExtras: return onOff(app_.extras && app_.extras->allUnlocked);
        case kSkipIntermissions: return onOff(app_.intermission.skipAll);
        default: return "";
        }
    }
    if (page == kDev) {
        switch (action) {
        case kPerf: return onOff(perf_);
        case kPause: return onOff(paused_);
        case kSpeed: return kSpeedNames[speed_];
        case kWireframe: return onOff(device_.Wireframe());
        case kScale: return kScaleNames[scale_];
        case kAspect: return aspect_;
        default: return "";
        }
    }
    return "";
}

void Trainer::Activate(int page, int action, int delta) {
    using game::app::CheatRecorder;
    if (page == kLevels) {
        if (delta) return;
        if (app_.IsMoviePlaying()) return Message("Not while a movie plays (Dev > Skip movie first)");
        CheatRecorder::Apply(app_, action);           // the level code: the warp, as typed on the pad
        open_ = false;                                // (the game runs again to load it)
        return Message("Warp to " + levels_[size_t(action)]);
    }
    if (page == kCheats) {
        if (delta) return;
        const bool needsLevel = action <= kInvulnerable;
        if (needsLevel && !(app_.CurrentLevel() && app_.CurrentLevel()->player)) return Message("Only in a level");
        CheatRecorder::Apply(app_, s32(kFirstCheatCode + u32(action)));
        // (code 26 falls through into 27 in the original: the extras flag toggles with the invulnerability)
        return Message(Items(kCheats)[size_t(action)].label + (Value(page, action).empty() ? "" : ": " + Value(page, action)));
    }
    switch (action) {
    case kPerf: perf_ = !perf_; break;
    case kPause: paused_ = !paused_; break;
    case kSpeed: speed_ = (speed_ + (delta < 0 ? 2 : 1)) % 3; break;
    case kWireframe: device_.SetWireframe(!device_.Wireframe()); break;
    case kScale:
        scale_ = (scale_ + (delta < 0 ? 3 : 1)) % 4;
        device_.SetRenderScale(kScales[scale_]);
        Message("Render scale " + std::string(kScaleNames[scale_]));
        break;
    case kAspect: {                                   // (config.ini's: the canvas is sized once, before App::Init)
        const std::string next = aspect_ == kAspects[0] ? kAspects[1] : kAspects[0];
        Config config;
        config.Load();
        config.Set("aspect", next);
        if (!config.Save()) return Message("Not saved: config.ini could not be written");
        aspect_ = next;
        Message("Aspect " + aspect_ + ": restart to apply");
        break;
    }
    case kSkipMovie:
        if (delta) return;
        if (!app_.IsMoviePlaying()) return Message("No movie playing");
        (void)app_.PlayMovie(nullptr, 0);
        Message("Movie skipped");
        break;
    case kScreenshot: {
        if (delta) return;
        char path[96];
        std::snprintf(path, sizeof path, "%s/shots/trainer_%llu.tga", kHomeDir,
                      (unsigned long long)(armGetSystemTick() / armGetSystemTickFreq()));
        open_ = false;                                // (the picture without the menu: the next presented frame)
        device_.RequestScreenshot(path);
        Message(std::string("Screenshot ") + path);
        break;
    }
    }
}

void Trainer::Warp(int code) {
    if (code >= 0 && code < int(levels_.size())) Activate(kLevels, code, 0);
}

void Trainer::Cheat(int cheat) {
    if (cheat >= 0 && cheat <= kSkipIntermissions) Activate(kCheats, cheat, 0);
}

void Trainer::SkipMovie() { Activate(kDev, kSkipMovie, 0); }

GameControl Trainer::Update(const NxGamepads& pads) {
    const u64 held = pads.Held(), down = pads.Down();
    if ((held & HidNpadButton_Minus) && (down & HidNpadButton_R)) {
        open_ = !open_;
    } else if (open_) {
        const std::vector<Item> items = Items(page_);
        int& sel = selection_[page_];
        if (down & HidNpadButton_B) open_ = false;
        else if ((down & HidNpadButton_L) && !(held & HidNpadButton_Minus)) page_ = (page_ + kPages - 1) % kPages;
        else if ((down & HidNpadButton_R) && !(held & HidNpadButton_Minus)) page_ = (page_ + 1) % kPages;
        else if (down & HidNpadButton_AnyUp) sel = (sel + int(items.size()) - 1) % int(items.size());
        else if (down & HidNpadButton_AnyDown) sel = (sel + 1) % int(items.size());
        else if (down & HidNpadButton_A) Activate(page_, items[size_t(sel)].action, 0);
        else if (down & HidNpadButton_AnyLeft) Activate(page_, items[size_t(sel)].action, -1);
        else if (down & HidNpadButton_AnyRight) Activate(page_, items[size_t(sel)].action, 1);
    }
    GameControl c;
    c.paused = open_ || paused_;
    c.step = paused_ && !open_ && (down & HidNpadButton_ZR);
    c.speed = kSpeeds[speed_];
    return c;
}

void Trainer::Draw() {
    device_.OverlayClear();                           // (a frame that never presented: its overlay is stale)
    // the fps of the presented frames
    const u64 now = armGetSystemTick();
    ++fpsFrames_;
    if (!fpsStart_) fpsStart_ = now;
    if (const double s = double(now - fpsStart_) / double(armGetSystemTickFreq()); s >= 0.5) {
        fps_ = fpsFrames_ / s;
        fpsFrames_ = 0, fpsStart_ = now;
    }
    if (perf_) DrawPerf();
    if (open_) DrawMenu();
    else if (!message_.empty() && Now() < messageUntil_) {
        const f32 w = f32(message_.size()) * 16 + 24;
        device_.OverlayRect(f32(device_.WindowWidth()) / 2 - w / 2, 660, w, 32, kPanel);
        device_.OverlayText(f32(device_.WindowWidth()) / 2 - w / 2 + 12, 668, 2, kText, message_);
    }
}

void Trainer::DrawPerf() {
    char a[128], b[192];
    std::snprintf(a, sizeof a, "%5.1f fps  frame %5.2f ms  game %5.2f ms  gpu %5.2f ms  draws %u", fps_,
                  frameTime_ * 1000.0, gameTime_ * 1000.0, device_.GpuMilliseconds(), draws_);
    const struct mallinfo mi = mallinfo();
    const AudioStats au = GetAudioStats();
    char audio[64] = "";
    if (au.running)
        std::snprintf(audio, sizeof audio, "  audio %.1f ms (%.0f%%) %u underruns", au.mixMs, au.load * 100.0,
                      au.underruns);
    std::snprintf(b, sizeof b, "heap %zu MB  gpu images %llu MB%s%s%s", size_t(mi.uordblks) >> 20,
                  (unsigned long long)(device_.ImageBytes() >> 20), audio, paused_ ? "  PAUSED (ZR: step)" : "",
                  speed_ ? (std::string("  speed ") + kSpeedNames[speed_]).c_str() : "");
    const f32 w = f32(std::max(std::strlen(a), std::strlen(b))) * 8 + 16;
    device_.OverlayRect(8, 8, w, 44, 0x000000B0);
    device_.OverlayText(16, 14, 1, kText, a);
    device_.OverlayText(16, 32, 1, kText, b);
}

void Trainer::DrawMenu() {
    const f32 W = 800, H = 560, x0 = (f32(device_.WindowWidth()) - W) / 2, y0 = (f32(device_.WindowHeight()) - H) / 2;
    device_.OverlayRect(x0, y0, W, H, kPanel);
    device_.OverlayText(x0 + 20, y0 + 16, 2, kTabOn, "futurama_nx trainer");
    // the tabs
    f32 tx = x0 + 20;
    for (int p = 0; p < kPages; ++p) {
        const f32 tw = f32(std::strlen(kPageNames[p])) * 16 + 24;
        device_.OverlayRect(tx, y0 + 48, tw, 30, p == page_ ? kTabOn : kTab);
        device_.OverlayText(tx + 12, y0 + 55, 2, p == page_ ? 0x0B1020FF : kText, kPageNames[p]);
        tx += tw + 8;
    }
    // the items (scrolled to keep the selection visible)
    const std::vector<Item> items = Items(page_);
    const int visible = page_ == kDev ? 8 : 13;
    int& sel = selection_[page_];
    int& top = scroll_[page_];
    if (sel < top) top = sel;
    if (sel >= top + visible) top = sel - visible + 1;
    f32 y = y0 + 96;
    for (int i = top; i < std::min(int(items.size()), top + visible); ++i, y += 30) {
        if (i == sel) device_.OverlayRect(x0 + 12, y - 4, W - 24, 28, kHighlight);
        device_.OverlayText(x0 + 24, y + 2, 2, kText, items[size_t(i)].label);
        const std::string v = Value(page_, items[size_t(i)].action);
        if (!v.empty())
            device_.OverlayText(x0 + W - 24 - f32(v.size()) * 16, y + 2, 2, v == "on" ? kGood : v == "off" ? kDim : kText,
                                v);
    }
    // the Dev page: the log's last lines
    if (page_ == kDev) {
        const std::vector<std::string> tail = LogTail();
        f32 ly = y0 + 360;
        device_.OverlayText(x0 + 20, ly, 1, kDim, "log");
        for (size_t i = tail.size() > 8 ? tail.size() - 8 : 0; i < tail.size(); ++i) {
            ly += 16;
            device_.OverlayText(x0 + 20, ly, 1, kText, tail[i].substr(0, 95));
        }
    }
    if (!message_.empty() && Now() < messageUntil_)
        device_.OverlayText(x0 + 20, y0 + H - 60, 2, message_.rfind("Not", 0) == 0 || message_.rfind("Only", 0) == 0 ? kBad : kGood,
                            message_.substr(0, 46));
    device_.OverlayText(x0 + 20, y0 + H - 28, 1, kDim,
                        "L / R page   up / down select   A apply   left / right change   B or - + R close");
}

}  // namespace fut::nx
