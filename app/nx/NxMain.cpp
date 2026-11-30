// futurama_nx: the game booted as upstream app/game/GameMain.cpp boots it (the App on the user's disc, drawn by the
// decompiled renderer), on the Switch: the deko3d backend (nx/DkDevice.h) instead of D3D11, libnx pads
// (nx/NxGamepads.h), fixed paths on the SD card (nx/NxLauncher.h), the clock from armGetSystemTick.
//
// Sound runs offline in M1 (the SDL shim has no audio output yet: the backend renders and drops each frame's
// samples, so the game logic still sees voices end). Saves go to sdmc:/switch/futurama_nx/saves.
//
// Test support, for runs with nobody at the Switch: stdout over nxlink and log.txt (nx/NxLog.h), the dev loop that
// takes the next build (nx/NxDevLoop.h: the game quits into it), scripted input / screenshots / quit
// (nx/NxAutotest.h). Without a disc, the reason is shown on a text screen, which closes itself after 10 s.
#include "core/XbeImage.h"
#include "core/fs/Vfs.h"
#include "engine/ni/ScreenCanvas.h"
#include "game/app/App.h"
#include "game/app/SaveStorage.h"
#include "game/sound/GameSound.h"
#include "game/text/TextObject.h"
#include "nx/DkDevice.h"
#include "nx/NxAutotest.h"
#include "nx/NxDevLoop.h"
#include "nx/NxGamepads.h"
#include "nx/NxLauncher.h"
#include "nx/NxLog.h"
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
    if (R_SUCCEEDED(socketInitializeDefault())) nxlink = nxlinkStdio() >= 0;
    nx::LogOpen();
    nx::Log("futurama_nx M1 (" __DATE__ " " __TIME__ "), stdout over nxlink: %s", nxlink ? "yes" : "no");
    if (appletGetAppletType() != AppletType_Application)
        nx::Log("warning: not in title takeover (applet mode has little memory): hold R when starting a game");
    LogMemory("start");
    // (the argument nodevloop: no dev loop this run, so it ends in the menu - the Switch handed back)
    bool devLoop = nx::ReadDevLoopConfig().enabled;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "nodevloop") devLoop = false;
    if (devLoop) nx::DevLoopStart();
    auto finish = [&](int rc) {
        nx::DevLoopStop();
        nx::LogClose();
        romfsExit();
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

    // ---- the device (the canvas 640 x 480: 4:3, the original's; the widescreen option is M6) ----
    nx::DkDevice device;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "diag") device.SetDiagnostics(true), nx::Log("diagnostics on");
    ni::ScreenCanvas::width = 640;
    device.SetCanvasSize(640, ni::ScreenCanvas::kHeight);
    device.SetRenderScale(0);                         // auto: the swap chain's 4:3 rectangle (960 x 720 handheld)
    if (!device.Init(1280, 720, error)) return finish(Fail(error));
    nx::Log("render scale %.3f", device.RenderScale());
    render::nixbox::NiXBoxRenderer renderer(device);  // the factory 0x0014C200 (App+0x104)
    nx::NxGamepads gamepads;
    const std::filesystem::path saveDir = std::string(nx::kHomeDir) + "/saves";
    game::app::HostSaveStorage saves(saveDir);
    saves.readDisc = [&](const std::string& path, std::vector<u8>& out) { return vfs.ReadFile(path, out); };

    // the sound layer as upstream (SdlSoundBackend with the step-based voice status), offline until M4
    platform::SdlSoundBackend::Options audioOptions;
    audioOptions.stepStatus = true;
    platform::SdlSoundBackend soundBackend(audioOptions);
    const bool soundOffline = !soundBackend.Init();
    if (soundOffline) soundBackend.InitOffline();
    nx::Log("sound: %s", soundOffline ? "offline (silent)" : "audout");
    std::vector<s32> soundDrop;
    {
        std::vector<u8> data;
        if (vfs.ReadFile("xbox/dsstdfx.bin", data)) soundBackend.SetEffectsImage(data);
        soundBackend.LoadXbeTables(xbeFile);
    }
    platform::MovieService movies(vfs, &soundBackend, xbeFile);
    sound::XboxSound sound(&soundBackend, [&](const std::string& path, std::vector<u8>& out) {
        return vfs.ReadFile(path, out);
    });
    game::app::AppServices sv;
    sv.readFile = [&](const std::string& path, std::vector<u8>& out) { return vfs.ReadFile(path, out); };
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
    u64 base = armGetSystemTick();                    // (moved forward by the time spent suspended, below)
    app.qpc = 0;
    app.input.onRumble = [&](const input::Pad& p) { gamepads.SetMotors(p.Port(), p.motorLeft, p.motorRight); };
    if (!app.Init(nullptr)) return finish(Fail("App::Init failed"));
    LogMemory("after App::Init");

    // ---- the loop ----
    u64 second = armGetSystemTick(), frameTicks = 0;
    u32 framesThisSecond = 0, drawsAtSecond = 0;
    s32 f = 0;
    // HOME and sleep: appletMainLoop blocks while the game is out of focus (the default focus mode of an
    // application suspends it); that time is taken out of the game's clock, so it resumes where it was (App::Frame
    // caps a long frame to six steps anyway; movies keep their own clock).
    for (;; ++f) {
        const u64 before = armGetSystemTick();
        if (!appletMainLoop()) break;
        if (const u64 away = armGetSystemTick() - before; Seconds(away) > 0.25) {
            base += away;
            nx::Log("resumed after %.1f s out of focus", Seconds(away));
        }
        if (nx::DevLoopPending()) {
            nx::Log("quitting at frame %d: starting the new build", f);
            break;
        }
        if (autotest.Quit(u32(f))) {
            nx::Log("autotest: quit at frame %d", f);
            break;
        }
        if (autotest.Active()) gamepads.Inject(autotest.Input(u32(f)));
        gamepads.Poll();
        if (const std::string shot = autotest.Screenshot(u32(f)); !shot.empty()) device.RequestScreenshot(shot);
        const u64 t0 = armGetSystemTick();
        app.frame = f;
        app.qpc = armGetSystemTick() - base;
        if (!app.Frame()) {                           // (the App quits: no context requested)
            nx::Log("the game quit at frame %d", f);
            break;
        }
        if (soundOffline) {                           // (offline: the published state rendered and dropped)
            soundDrop.clear();
            soundBackend.RenderFrames(25 * app.lastSteps, soundDrop);   // 800 samples per 1/60 s step
        }
        frameTicks += armGetSystemTick() - t0;
        ++framesThisSecond;
        if (Seconds(armGetSystemTick() - second) >= 5.0) {
            const double s = Seconds(armGetSystemTick() - second);
            nx::Log("frame %d: %.1f fps, %.2f ms per frame (game + render), %.0f draws per frame", f,
                    framesThisSecond / s, Seconds(frameTicks) * 1000.0 / std::max(framesThisSecond, 1u),
                    double(device.draws() - drawsAtSecond) / std::max(framesThisSecond, 1u));
            second = armGetSystemTick(), frameTicks = 0, framesThisSecond = 0, drawsAtSecond = device.draws();
        }
    }
    device.WaitIdle();
    LogMemory("end");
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
