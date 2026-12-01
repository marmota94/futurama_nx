// futurama_nx: the game booted as upstream app/game/GameMain.cpp boots it (the App on the user's disc, drawn by the
// decompiled renderer), on the Switch: the deko3d backend (nx/DkDevice.h) instead of D3D11, libnx pads
// (nx/NxGamepads.h), fixed paths on the SD card (nx/NxLauncher.h), the clock from armGetSystemTick.
//
// Widescreen as upstream's --aspect (engine/ni/ScreenCanvas.h): the canvas 854 x 480 at 16:9 (the default) or the
// original's 640 x 480 at 4:3, from config.ini (nx/NxConfig.h) or the launch argument aspect=16:9 / aspect=4:3.
//
// Sound: the upstream SdlSoundBackend through audout (nx/NxAudio.h: the SDL shim's audio stream, pulled by a thread
// on core 2). Without audout it runs offline as upstream does (each frame's samples rendered and dropped, so the game
// logic still sees voices end). Saves go to sdmc:/switch/futurama_nx/saves.
//
// Test support, for runs with nobody at the Switch: stdout over nxlink and log.txt (nx/NxLog.h), the dev loop that
// takes the next build (nx/NxDevLoop.h: the game quits into it), scripted input / screenshots / quit
// (nx/NxAutotest.h). Without a disc, the reason is shown on a text screen, which closes itself after 10 s.
//
// The trainer (nx/NxTrainer.h: hold - and press R) pauses the game, applies the game's own cheat codes, warps to a
// level, and has the dev options (perf overlay, frame step, speed, wireframe, render scale, aspect, screenshots).
#include "core/XbeImage.h"
#include "core/fs/Vfs.h"
#include "engine/ni/ScreenCanvas.h"
#include "game/app/App.h"
#include "game/app/SaveStorage.h"
#include "game/sound/GameSound.h"
#include "game/text/TextObject.h"
#include "nx/DkDevice.h"
#include "nx/NxAudio.h"
#include "nx/NxAutotest.h"
#include "nx/NxConfig.h"
#include "nx/NxDevLoop.h"
#include "nx/NxGamepads.h"
#include "nx/NxLauncher.h"
#include "nx/NxLog.h"
#include "nx/NxDspBench.h"
#include "nx/NxProfiler.h"
#include "nx/NxTrainer.h"
#include "platform/sdl/MovieService.h"
#include "platform/sdl/SdlSoundBackend.h"
#include "render/nixbox/NiXBoxRenderer.h"

#include <switch.h>

#include <malloc.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace fut;

namespace {

bool nxlink = false;

// The launcher's test of a disc (as upstream GameMain.cpp CheckDisc): opens, has a default.xbe, NTSC-U or PAL build.
bool CheckDisc(const std::string& source, std::string& error) {
    fs::Vfs vfs;
    if (!vfs.Open(source, error)) return false;
    std::vector<u8> data;
    if (!vfs.ReadFile("default.xbe", data)) {
        error = "default.xbe not found";
        return false;
    }
    xbe::XbeImage probe;
    return probe.Load(std::move(data), &error);
}

double Seconds(u64 ticks) { return double(ticks) / double(armGetSystemTickFreq()); }

void LogMemory(const char* when) {
    u64 total = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    const struct mallinfo mi = mallinfo();
    nx::Log("memory (%s): %llu MB for the process, %zu MB of the heap in use", when,
            (unsigned long long)(total >> 20), size_t(mi.uordblks) >> 20);
}

// A start-up error on the console text screen (no graphics yet): shown 10 s, or until + is pressed.
int Fail(const std::string& text) {
    nx::Log("%s", text.c_str());
    consoleInit(nullptr);
    std::printf("futurama_nx\n\n%s\n\nSee %s/log.txt. Closing in 10 s (+ closes now).\n", text.c_str(), nx::kHomeDir);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    const u64 start = armGetSystemTick();
    while (appletMainLoop() && Seconds(armGetSystemTick() - start) < 10.0 && !nx::DevLoopPending()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    int nxlinkSocket = -1;
    if (R_SUCCEEDED(socketInitializeDefault())) nxlinkSocket = nxlinkStdio(), nxlink = nxlinkSocket >= 0;
    nx::LogOpen();
    nx::LogSetStdoutSocket(nxlinkSocket);
    nx::Log("futurama_nx (" __DATE__ " " __TIME__ "), stdout over nxlink: %s", nxlink ? "yes" : "no");
    if (appletGetAppletType() != AppletType_Application)
        nx::Log("warning: not in title takeover (applet mode has little memory): hold R when starting a game");
    LogMemory("start");
    // (the argument nodevloop: no dev loop this run, so it ends in the menu - the Switch handed back)
    bool devLoop = nx::ReadDevLoopConfig().enabled;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "nodevloop") devLoop = false;
    if (devLoop) nx::DevLoopStart();
    auto finish = [&](int rc) {
        nx::ProfilerShutdown();
        nx::DevLoopStop();
        romfsExit();
        nx::DevLoopInstall();                         // (the running .nro is closed only now)
        nx::LogClose();
        socketExit();
        return rc;
    };
    if (R_FAILED(romfsInit())) return finish(Fail("romfs missing (the .nro is damaged)"));

    // ---- the disc and the original's data tables ----
    std::string error;
    const std::string source = nx::FindDisc(CheckDisc, error);
    if (source.empty())
        return finish(Fail("No disc found. Copy the extracted disc to " + std::string(nx::kHomeDir) +
                           "/game/ (game/default.xbe must exist).\n\n" + error));
    fs::Vfs vfs;
    if (!vfs.Open(source, error)) return finish(Fail(source + ": " + error));
    {
        std::vector<u8> data;
        if (!vfs.ReadFile("default.xbe", data)) return finish(Fail(source + ": default.xbe not found"));
        if (!xbe::LoadGameImage(std::move(data), &error)) return finish(Fail(source + ": " + error));
    }
    nx::Log("disc: %s (%s, %zu archives)", source.c_str(), vfs.IsPal() ? "PAL" : "NTSC", vfs.Archives().Count());
    const std::vector<u8>& xbeFile = xbe::GameImage().Bytes();

    nx::Autotest autotest;
    std::string script;                               // (the argument autotest=a:b,c:d: lines and spaces)
    for (int i = 1; i < argc; ++i)
        if (std::string a = argv[i]; a.rfind("autotest=", 0) == 0) {
            script = a.substr(9);
            std::replace(script.begin(), script.end(), ',', '\n');
            std::replace(script.begin(), script.end(), ':', ' ');
        }
    // (the file is one-shot: tools/deploy.sh uploads it over FTP before each scripted run - sphaira cuts launch
    // arguments at about 250 characters - and the run deletes it, so the next ordinary start is not scripted)
    const std::string scriptFile = std::string(nx::kHomeDir) + "/autotest.txt";
    if (!script.empty()) autotest.LoadText(script);
    else if (autotest.Load(scriptFile)) std::remove(scriptFile.c_str());
    if (autotest.Active()) mkdir((std::string(nx::kHomeDir) + "/shots").c_str(), 0777);

    // ---- the device (the canvas round(480 x aspect) x 480: 854 at 16:9, 640 at 4:3, the original's) ----
    nx::DkDevice device;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "diag") device.SetDiagnostics(true), nx::Log("diagnostics on");
    {   // the aspect: config.ini's (nx/NxConfig.h), or the argument aspect=16:9 / aspect=4:3 (autotest runs)
        nx::Config config;
        config.Load();
        std::string text = config.Get("aspect", nx::kDefaultAspect);
        for (int i = 1; i < argc; ++i)
            if (std::string a = argv[i]; a.rfind("aspect=", 0) == 0) text = a.substr(7);
        if (nx::ParseAspect(text) <= 0) {
            nx::Log("aspect '%s' not understood: %s", text.c_str(), nx::kDefaultAspect);
            text = nx::kDefaultAspect;
        }
        const double aspect = nx::ParseAspect(text);
        ni::ScreenCanvas::width = nx::CanvasWidth(aspect);
        device.SetCanvasSize(ni::ScreenCanvas::width, ni::ScreenCanvas::kHeight);   // (before Init, as upstream)
        nx::Log("canvas %u x %u (aspect %s)", ni::ScreenCanvas::width, ni::ScreenCanvas::kHeight, text.c_str());
    }
    device.SetRenderScale(0);                         // auto: the canvas's shape fitted to the swap chain
    // (docked: 1920 x 1080, the canvas at 2x; the mode is followed every frame)
    bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    if (!device.Init(docked ? 1920 : 1280, docked ? 1080 : 720, error)) return finish(Fail(error));
    nx::Log("render scale %.3f", device.RenderScale());
    render::nixbox::NiXBoxRenderer renderer(device);  // the factory 0x0014C200 (App+0x104)
    nx::NxGamepads gamepads;
    const std::filesystem::path saveDir = std::string(nx::kHomeDir) + "/saves";
    game::app::HostSaveStorage saves(saveDir);
    saves.readDisc = [&](const std::string& path, std::vector<u8>& out) { return vfs.ReadFile(path, out); };

    // the sound layer as upstream (SdlSoundBackend with the step-based voice status); offline if audout fails
    platform::SdlSoundBackend::Options audioOptions;
    audioOptions.stepStatus = true;
    platform::SdlSoundBackend soundBackend(audioOptions);
    if (autotest.RecordSeconds()) nx::AudioRecordStart(autotest.RecordSeconds());
    const bool soundOffline = !soundBackend.Init();
    if (soundOffline) soundBackend.InitOffline();
    nx::Log("sound: %s", soundOffline ? "offline (silent)" : "audout");
    std::vector<s32> soundDrop;
    {
        std::vector<u8> data;
        if (vfs.ReadFile("xbox/dsstdfx.bin", data)) soundBackend.SetEffectsImage(data);
        for (const bool game : {true, false}) {
            if (!autotest.DspBench()) break;
            u64 hash = 0;
            double us = 0;
            if (game) nx::ProfilerInit(), nx::ProfilerStart();   // (the game mode's hot spots, as "prof dspbench")
            const bool ok = nx::DspBenchRun(data, xbeFile, game, hash, us, error);
            if (game) nx::ProfilerStop(), nx::ProfilerReport("dspbench", 96);
            if (ok)
                nx::Log("dspbench %s: hash %016llx, %.2f us per frame", game ? "game" : "full", (unsigned long long)hash, us);
            else nx::Log("dspbench %s: %s", game ? "game" : "full", error.c_str());
        }
        soundBackend.LoadXbeTables(xbeFile);
    }
    platform::MovieService movies(vfs, &soundBackend, xbeFile);
    sound::XboxSound sound(&soundBackend, [&](const std::string& path, std::vector<u8>& out) {
        return vfs.ReadFile(path, out);
    });
    game::app::AppServices sv;
    // (the game's reads timed: a long frame's share spent reading the SD card, M6 item 15)
    u64 readTicks = 0, readBytes = 0;
    sv.readFile = [&](const std::string& path, std::vector<u8>& out) {
        const u64 t = armGetSystemTick();
        const bool ok = vfs.ReadFile(path, out);
        readTicks += armGetSystemTick() - t, readBytes += out.size();
        return ok;
    };
    sv.streamFile = sv.readFile;
    sv.sound = &sound;
    sv.movies = &movies;
    sv.readPad = [&](u32 port) -> const input::GamepadState* { return gamepads.State(port); };
    sv.deviceChanges = [&](u32& ins, u32& rem) { return gamepads.TakeChanges(ins, rem); };
    sv.renderer = &renderer;
    sv.saves = &saves;
    sv.qpf = armGetSystemTickFreq();
    sv.pal = vfs.IsPal();
    text::CreateAppFont(sv.readFile);
    game::app::App app(sv);
    app.qpc = 0;
    app.input.onRumble = [&](const input::Pad& p) { gamepads.SetMotors(p.Port(), p.motorLeft, p.motorRight); };
    if (!app.Init(nullptr)) return finish(Fail("App::Init failed"));
    LogMemory("after App::Init");
    nx::Trainer trainer(app, device);

    // ---- the loop ----
    // The game's clock (App::qpc) is its own: it advances with real time times the trainer's speed, stops while the
    // game is paused (the trainer open, or Dev > pause: then ZR adds exactly one fixed step, 1/50 s PAL, 1/60 s
    // NTSC), and leaves out the time out of focus (HOME, sleep: appletMainLoop blocks; App::Frame caps a long frame to
    // six steps anyway; movies keep their own clock).
    const u64 freq = armGetSystemTickFreq();
    const u64 fixedStep = freq / (sv.pal ? 50 : 60) + 1;
    u64 gameClock = 0, last = armGetSystemTick();
    u64 second = last, frameTicks = 0;
    u32 framesThisSecond = 0, drawsAtSecond = 0, drawsAtFrame = 0;
    // (the 5 s log line's CPU / GPU numbers: the CPU's own work is the frame less its waits for the GPU and vsync;
    // a frame whose interval is over 20 ms missed a vsync)
    u64 busyTicks = 0, busyMax = 0, intervalMax = 0;
    double gpuSum = 0, gpuMax = 0;
    u32 slowFrames = 0;
    s32 profileEnd = -1;                              // (autotest profile: the frame its report is due)
    std::string profileLabel = "start";
    u64 readAtFrame = 0, bytesAtFrame = 0;            // (the reads before this frame: readTicks, readBytes)
    s32 f = 0;
    for (;; ++f) {
        const u64 before = armGetSystemTick();
        if (!appletMainLoop()) break;
        const u64 now = armGetSystemTick();
        u64 delta = now - last;
        last = now;
        if (const u64 away = now - before; Seconds(away) > 0.25) {
            delta = delta > away ? delta - away : 0;
            nx::Log("resumed after %.1f s out of focus", Seconds(away));
        }
        if (const bool now = appletGetOperationMode() == AppletOperationMode_Console; now != docked) {
            docked = now;
            nx::Log("operation mode: %s", docked ? "docked" : "handheld");
            device.SetWindowSize(docked ? 1920 : 1280, docked ? 1080 : 720);
        }
        if (nx::DevLoopPending()) {
            nx::Log("quitting at frame %d: starting the new build", f);
            break;
        }
        if (autotest.Quit(u32(f))) {
            nx::Log("autotest: quit at frame %d", f);
            break;
        }
        if (f == profileEnd) nx::ProfilerStop(), nx::ProfilerReport(profileLabel.c_str(), 96), profileEnd = -1;
        if (autotest.Active()) gamepads.Inject(autotest.Input(u32(f))), gamepads.InjectRaw(autotest.RawInput(u32(f)));
        gamepads.Poll();
        const nx::GameControl control = trainer.Update(gamepads);
        if (const std::string shot = autotest.Screenshot(u32(f)); !shot.empty()) device.RequestScreenshot(shot);
        for (const nx::Autotest::Action& a : autotest.Actions(u32(f))) {
            if (a.command == "warp") {                // (the memory before each warp: M6 item 14, the heap per level)
                profileLabel = "code" + std::to_string(int(a.value));
                LogMemory(("before warp to " + profileLabel).c_str());
                nx::Log("image memory: %llu MB", (unsigned long long)(device.ImageBytes() >> 20));
                trainer.Warp(int(a.value));
            } else if (a.command == "profile") nx::ProfilerInit(), nx::ProfilerStart(), profileEnd = f + s32(a.value);
            else if (a.command == "profile_audio") {
                nx::ProfilerInit(), nx::ProfilerTarget(nx::AudioThreadHandle()), nx::ProfilerStart();
                profileLabel = "audio", profileEnd = f + s32(a.value);
            } else if (a.command == "cheat") trainer.Cheat(int(a.value));
            else if (a.command == "skipmovie") trainer.SkipMovie();
            else if (a.command == "gpuprof") device.RequestGpuProfile();
            else if (a.command == "gpuexp") device.SetExperiment(int(a.value));
            else if (a.command == "scale") device.SetRenderScale(a.value), nx::Log("render scale %.3f", device.RenderScale());
        }
        trainer.Draw();                               // (the overlay: drawn by this frame's Swap or Present)
        const u64 t0 = armGetSystemTick(), wait0 = device.WaitTicks();
        if (control.paused && !control.step) {        // the game paused: the last picture again, with the overlay
            device.Present();
            trainer.Timings(Seconds(delta), 0, 0);
            continue;
        }
        gameClock += control.paused ? fixedStep : u64(double(delta) * control.speed);
        app.frame = f;
        app.qpc = gameClock;
        if (!app.Frame()) {                           // (the App quits: no context requested)
            nx::Log("the game quit at frame %d", f);
            break;
        }
        if (soundOffline) {                           // (offline: the published state rendered and dropped)
            soundDrop.clear();
            soundBackend.RenderFrames(25 * app.lastSteps, soundDrop);   // 800 samples per 1/60 s step
        }
        const u64 t1 = armGetSystemTick();
        const u32 frameDraws = device.draws() - drawsAtFrame;
        trainer.Timings(Seconds(delta), Seconds(t1 - t0), frameDraws);
        drawsAtFrame = device.draws();
        frameTicks += t1 - t0;
        ++framesThisSecond;
        const u64 busy = (t1 - t0) - std::min(t1 - t0, device.WaitTicks() - wait0);
        busyTicks += busy, busyMax = std::max(busyMax, busy), intervalMax = std::max(intervalMax, delta);
        gpuSum += device.GpuMilliseconds(), gpuMax = std::max(gpuMax, device.GpuMilliseconds());
        if (Seconds(delta) > 0.020) ++slowFrames;
        nx::ProfilerFrame(Seconds(busy) > 0.014);
        if (const nx::DkDevice::FrameStats g = device.LastFrameStats(); g.gpuMs > 15.0 && g.gpuMs < 100.0)
            nx::Log("slow gpu frame (%d - 2): %.2f ms, %u draws (%u blended, %u simple), %u vertices, %u target binds, "
                    "%u KB uploaded", f, g.gpuMs, g.draws, g.blended, g.simple, g.vertices, g.targetBinds,
                    g.uploadBytes >> 10);
        if (Seconds(busy) > 0.016)
            nx::Log("slow frame %d: cpu %.2f ms, %u game steps, %u draws, %.2f ms reading %llu KB", f,
                    Seconds(busy) * 1000.0, app.lastSteps, frameDraws, Seconds(readTicks - readAtFrame) * 1000.0,
                    (unsigned long long)((readBytes - bytesAtFrame) >> 10));
        readAtFrame = readTicks, bytesAtFrame = readBytes;
        if (Seconds(t1 - second) >= 5.0) {
            const double s = Seconds(t1 - second);
            const u32 n = std::max(framesThisSecond, 1u);
            const nx::AudioStats a = nx::GetAudioStats();
            const char* level = app.LevelName();
            nx::Log("frame %d [%s]: %.1f fps, %.2f ms per frame (game + render), %.0f draws per frame; cpu %.2f ms "
                    "(max %.2f), gpu %.2f ms (max %.2f), longest frame %.1f ms, %u over 20 ms; audio mix %.2f ms "
                    "(max %.2f, load %.0f%%), %u underruns",
                    f, level[0] ? level : "-", framesThisSecond / s, Seconds(frameTicks) * 1000.0 / n,
                    double(device.draws() - drawsAtSecond) / n, Seconds(busyTicks) * 1000.0 / n,
                    Seconds(busyMax) * 1000.0, gpuSum / n, gpuMax, Seconds(intervalMax) * 1000.0, slowFrames, a.mixMs,
                    a.mixMaxMs, a.load * 100.0, a.underruns);
            second = t1, frameTicks = 0, framesThisSecond = 0, drawsAtSecond = device.draws();
            busyTicks = busyMax = intervalMax = 0, gpuSum = gpuMax = 0, slowFrames = 0;
        }
    }
    device.WaitIdle();
    LogMemory("end");
    if (autotest.RecordSeconds()) nx::AudioRecordSave(std::string(nx::kHomeDir) + "/audio.wav");
    // (a scripted run that ended with the dev loop on: wait for the next build instead of quitting to the menu,
    // so the next test needs nobody at the Switch)
    if (autotest.Quit(u32(f)) && !nx::DevLoopPending()) {
        const nx::DevLoopConfig loop = nx::ReadDevLoopConfig();
        if (loop.enabled && devLoop) {
            nx::Log("waiting %.0f s for the next build", loop.waitSeconds);
            const u64 start = armGetSystemTick();
            while (appletMainLoop() && !nx::DevLoopPending() && Seconds(armGetSystemTick() - start) < loop.waitSeconds)
                svcSleepThread(100000000);
        }
    }
    nx::Log("%d frames", f);
    return finish(0);
}
