// The port's log; see NxLog.h.
#include "nx/NxLog.h"

#include "nx/NxLauncher.h"

#include <cstdio>
#include <mutex>

namespace fut::nx {
namespace {

std::FILE* file = nullptr;
std::mutex lock;                                  // (the audio and movie threads log too, from M4)

}  // namespace

void LogOpen() {
    std::lock_guard<std::mutex> g(lock);
    if (!file) file = std::fopen((std::string(kHomeDir) + "/log.txt").c_str(), "w");
}

void LogClose() {
    std::lock_guard<std::mutex> g(lock);
    if (file) std::fclose(file);
    file = nullptr;
}

void LogV(const char* fmt, std::va_list args) {
    std::lock_guard<std::mutex> g(lock);
    std::va_list copy;
    va_copy(copy, args);
    std::vprintf(fmt, args);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    if (file) {
        std::vfprintf(file, fmt, copy);
        std::fputc('\n', file);
        std::fflush(file);
    }
    va_end(copy);
}

void Log(const char* fmt, ...) {
    std::va_list args;
    va_start(args, fmt);
    LogV(fmt, args);
    va_end(args);
}

}  // namespace fut::nx
