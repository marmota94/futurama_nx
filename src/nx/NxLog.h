// The port's log: every line goes to stdout (nxlink, when the .nro was sent with nxlink -s) and to
// sdmc:/switch/futurama_nx/log.txt (rewritten each run, flushed per line so a crash keeps what came before it).
#pragma once

#include <cstdarg>
#include <string>
#include <vector>

namespace fut::nx {

// The last lines logged (at most 16, oldest first): the trainer's log page.
std::vector<std::string> LogTail();

void LogOpen();                                   // (after the SD card is mounted; before any Log)
// The nxlink socket behind stdout / stderr (nxlinkStdio's result): writes to it give up after 2 s, and the first
// failed line shuts it, so a lost link (Wi-Fi, nxlink gone) no longer blocks the game's prints; log.txt keeps all.
void LogSetStdoutSocket(int fd);
void LogClose();
void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogV(const char* fmt, std::va_list args);

}  // namespace fut::nx
