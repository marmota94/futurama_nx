// The dev loop: the app takes the next build itself, so the Switch is tested with nobody at it. A thread listens on
// the netloader port (28280) for nxlink (tools/deploy.sh), receives the .nro into sdmc:/switch/futurama_nx/ and
// sets it as the next program to load (envSetNextLoad); the app then quits and the loader starts the new build, with
// its stdout back to the nxlink that sent it.
//
// Off unless sdmc:/switch/futurama_nx/devloop.txt exists: the port accepts code from anyone on the network. The
// file holds the number of seconds the M0 app waits for a build before it closes (empty: 600).
#pragma once

#include <string>

namespace fut::nx {

struct DevLoopConfig {
    bool enabled = false;
    double waitSeconds = 600;
};
DevLoopConfig ReadDevLoopConfig();

void DevLoopStart();                              // (after socketInitialize; no-op if the thread runs)
void DevLoopStop();
// True once a build was received and set as the next load: the app should quit now.
bool DevLoopPending();
// After DevLoopStop and romfsExit: the received build (kept as <name>.part) replaces the running one. The running
// .nro cannot be deleted while its romfs is mounted (the file is open). False if nothing was received or the
// replace failed (logged).
bool DevLoopInstall();

}  // namespace fut::nx
