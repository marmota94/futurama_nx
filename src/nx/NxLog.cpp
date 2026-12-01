// The port's log; see NxLog.h.
#include "nx/NxLog.h"

#include "nx/NxLauncher.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <cstdio>
#include <mutex>

namespace fut::nx {
namespace {

std::FILE* file = nullptr;
std::mutex lock;                                  // (the audio and movie threads log too, from M4)
std::vector<std::string> tail;
constexpr size_t kTail = 16;
int stdoutSocket = -1;
bool stdoutLost = false;

}  // namespace

std::vector<std::string> LogTail() {
    std::lock_guard<std::mutex> g(lock);
    return tail;
}

void LogOpen() {
    std::lock_guard<std::mutex> g(lock);
    if (!file) file = std::fopen((std::string(kHomeDir) + "/log.txt").c_str(), "w");
}

void LogSetStdoutSocket(int fd) {
    std::lock_guard<std::mutex> g(lock);
    stdoutSocket = fd;
    if (fd < 0) return;
    timeval timeout{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
}

void LogClose() {
    std::lock_guard<std::mutex> g(lock);
    if (file) std::fclose(file);
    file = nullptr;
}

void LogV(const char* fmt, std::va_list args) {
    std::lock_guard<std::mutex> g(lock);
    std::va_list copy, line;
    va_copy(copy, args);
    va_copy(line, args);
    char text[160];
    std::vsnprintf(text, sizeof text, fmt, line);
    va_end(line);
    if (tail.size() == kTail) tail.erase(tail.begin());
    tail.emplace_back(text);
    if (file) {                                   // (the file first: it has the line even if stdout fails)
        std::vfprintf(file, fmt, copy);
        std::fputc('\n', file);
        std::fflush(file);
    }
    va_end(copy);
    if (stdoutLost) return;
    std::vprintf(fmt, args);
    std::fputc('\n', stdout);
    if (std::fflush(stdout) != 0 || std::ferror(stdout)) {
        stdoutLost = true;                        // (shut: every later write, the game's stderr too, fails at once)
        if (stdoutSocket >= 0) shutdown(stdoutSocket, SHUT_RDWR);
        if (file) std::fputs("(stdout over nxlink lost: log.txt only from here)\n", file), std::fflush(file);
    }
}

void Log(const char* fmt, ...) {
    std::va_list args;
    va_start(args, fmt);
    LogV(fmt, args);
    va_end(args);
}

}  // namespace fut::nx
