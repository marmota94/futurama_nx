// The port's log; see NxLog.h.
#include "nx/NxLog.h"

#include "nx/NxLauncher.h"

#include <cstdio>
#include <mutex>

namespace fut::nx {
namespace {

std::FILE* file = nullptr;
std::mutex lock;                                  // (the audio and movie threads log too, from M4)
std::vector<std::string> tail;
constexpr size_t kTail = 16;

}  // namespace

std::vector<std::string> LogTail() {
    std::lock_guard<std::mutex> g(lock);
    return tail;
}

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
    std::va_list copy, line;
    va_copy(copy, args);
    va_copy(line, args);
    char text[160];
    std::vsnprintf(text, sizeof text, fmt, line);
    va_end(line);
    if (tail.size() == kTail) tail.erase(tail.begin());
    tail.emplace_back(text);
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
