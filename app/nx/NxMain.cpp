// futurama_nx, M0 (toolchain and test loop): no game yet. The .nro brings up the console text screen, stdout over
// nxlink and log.txt, then checks what M1 builds on: the process's memory (title takeover or applet mode), the disc
// on the SD card (NxLauncher.h), its default.xbe loaded as the game image (core/XbeImage.h) and the archives the Vfs
// mounts, with the read speed of the SD card. It closes itself after 5 s (+ sooner), or with the dev loop on
// (NxDevLoop.h) when the next build arrives.
#include "core/XbeImage.h"
#include "core/fs/Vfs.h"
#include "nx/NxDevLoop.h"
#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <switch.h>

#include <malloc.h>

#include <cstdio>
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

const char* AppletName(AppletType type) {
    switch (type) {
    case AppletType_Application: return "application (title takeover)";
    case AppletType_SystemApplication: return "system application";
    case AppletType_LibraryApplet: return "library applet (album: limited memory)";
    case AppletType_OverlayApplet: return "overlay applet";
    case AppletType_SystemApplet: return "system applet";
    default: return "unknown";
    }
}

// (libnx reserves the whole of the process's free memory as the heap at start, so the kernel's "used" is always
// about the total; what the game has taken is malloc's own count)
void LogMemory() {
    u64 total = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    const struct mallinfo mi = mallinfo();
    nx::Log("memory: %llu MB for the process, %zu MB of the heap in use", (unsigned long long)(total >> 20),
            size_t(mi.uordblks) >> 20);
}

// The M0 checks; false when the disc is missing or broken (the reason is logged).
bool Check() {
    nx::Log("futurama_nx M0 (" __DATE__ " " __TIME__ ")");
    nx::Log("stdout over nxlink: %s", nxlink ? "yes" : "no");
    nx::Log("applet type: %s", AppletName(appletGetAppletType()));
    LogMemory();

    const u64 t0 = armGetSystemTick();
    std::string error;
    const std::string source = nx::FindDisc(CheckDisc, error);
    if (source.empty()) {
        nx::Log("no disc found:\n%s", error.c_str());
        nx::Log("copy the extracted disc to %s/game/ (game/default.xbe must exist)", nx::kHomeDir);
        return false;
    }
    nx::Log("disc: %s (search %.2f s)", source.c_str(), Seconds(armGetSystemTick() - t0));

    fs::Vfs vfs;
    if (!vfs.Open(source, error)) {
        nx::Log("%s: %s", source.c_str(), error.c_str());
        return false;
    }
    nx::Log("region: %s, %zu archives mounted", vfs.IsPal() ? "PAL" : "NTSC", vfs.Archives().Count());
    for (size_t i = 0; i < vfs.Archives().Count(); ++i) nx::Log("  %s", vfs.Archives().PathOf(i).c_str());

    std::vector<u8> data;
    if (!vfs.ReadFile("default.xbe", data)) {
        nx::Log("default.xbe not readable");
        return false;
    }
    const size_t xbeSize = data.size();
    if (!xbe::LoadGameImage(std::move(data), &error)) {
        nx::Log("default.xbe: %s", error.c_str());
        return false;
    }
    nx::Log("default.xbe: %zu bytes, loaded as the game image", xbeSize);

    // the SD card's read speed through the game's own disc reads (M2 compares level loads against the DVD): the
    // last archive mounted, 64 MB at most, in 4 MB reads
    if (vfs.Archives().Count() > 0) {
        const std::string name = vfs.Archives().PathOf(vfs.Archives().Count() - 1);
        u64 size = 0;
        vfs.DiscFileSize(name, size);
        std::vector<u8> buffer(4u << 20);
        u64 total = 0;
        const u64 r0 = armGetSystemTick();
        while (total < (64u << 20) && total + buffer.size() <= size) {
            if (!vfs.ReadDisc(name, total, buffer.data(), buffer.size())) break;
            total += buffer.size();
        }
        const double s = Seconds(armGetSystemTick() - r0);
        nx::Log("read %llu MB of %s (%llu MB) in %.2f s: %.1f MB/s", (unsigned long long)(total >> 20), name.c_str(),
                (unsigned long long)(size >> 20), s, s > 0 ? double(total) / (1 << 20) / s : 0.0);
    }
    LogMemory();
    return true;
}

}  // namespace

int main(int, char**) {
    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    if (R_SUCCEEDED(socketInitializeDefault())) nxlink = nxlinkStdio() >= 0;
    nx::LogOpen();

    const bool ok = Check();
    // auto close: nobody is at the Switch during tests, so the app never waits for a button (+ quits early). With
    // the dev loop on (NxDevLoop.h) it waits for the next build instead, and quits into it when it arrives.
    const nx::DevLoopConfig devLoop = nx::ReadDevLoopConfig();
    const double closeAfter = devLoop.enabled ? devLoop.waitSeconds : 5.0;
    if (devLoop.enabled) nx::DevLoopStart();
    nx::Log("M0 checks %s. Closing in %.0f s (+ closes now).", ok ? "passed" : "failed", closeAfter);
    consoleUpdate(nullptr);

    const u64 start = armGetSystemTick();
    while (appletMainLoop() && Seconds(armGetSystemTick() - start) < closeAfter && !nx::DevLoopPending()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    if (nx::DevLoopPending()) nx::Log("closing: starting the new build");
    nx::DevLoopStop();
    nx::LogClose();

    socketExit();
    consoleExit(nullptr);
    return 0;
}
