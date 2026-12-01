// The main thread's sampling profiler; see NxProfiler.h.
#include "nx/NxProfiler.h"

#include "nx/NxLog.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace fut::nx {
namespace {

Handle target = INVALID_HANDLE;
Thread sampler;
bool samplerMade = false;
std::atomic<bool> sampling{false}, quit{false};
Mutex lock;
std::unordered_map<u64, u32> counts;                  // (64-byte block of code -> samples)
std::unordered_map<u64, u32> slowCounts;              // (the same, for the slow frames only)
std::vector<u64> frame;                               // (this frame's blocks so far)
std::atomic<int> frameEnd{0};                         // (the main loop's frame end: 1, 2 slow; taken by the sampler)
u32 total = 0, outside = 0, slowTotal = 0;
u64 lastOutside = 0;
u64 base = 0;                                         // (the .nro's first byte: the .elf's address 0)

void Run(void*) {
    while (!quit.load()) {
        svcSleepThread(1000000);
        if (!sampling.load()) continue;
        // (the frame ends are taken here, so the main thread never waits for the lock during a run)
        if (const int end = frameEnd.exchange(0)) {
            mutexLock(&lock);
            if (end == 2) {
                for (u64 b : frame) ++slowCounts[b];
                slowTotal += u32(frame.size());
            }
            frame.clear();
            mutexUnlock(&lock);
        }
        if (R_FAILED(svcSetThreadActivity(target, ThreadActivity_Paused))) continue;
        ThreadContext ctx;
        const bool ok = R_SUCCEEDED(svcGetThreadContext3(&ctx, target));
        svcSetThreadActivity(target, ThreadActivity_Runnable);
        if (!ok) continue;
        const u64 pc = ctx.pc.x;
        mutexLock(&lock);
        ++total;
        if (pc >= base && pc - base < 0x10000000) ++counts[(pc - base) >> 6], frame.push_back((pc - base) >> 6);
        else ++outside, lastOutside = pc;             // (the kernel, another module: a wait in a service call)
        mutexUnlock(&lock);
    }
}

void Report(const char* label, const std::unordered_map<u64, u32>& map, u32 n, u32 out, u64 last, u32 blocks) {
    std::vector<std::pair<u64, u32>> top(map.begin(), map.end());
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (top.size() > blocks) top.resize(blocks);
    Log("prof %s: %u samples, %u outside the .nro (last 0x%llx, .nro at 0x%llx)", label, n, out,
        (unsigned long long)last, (unsigned long long)base);
    std::string line;
    for (size_t i = 0; i < top.size(); ++i) {
        char item[32];
        std::snprintf(item, sizeof item, " %llx:%u", (unsigned long long)(top[i].first << 6), top[i].second);
        line += item;
        if (i % 12 == 11 || i + 1 == top.size()) Log("prof %s:%s", label, line.c_str()), line.clear();
    }
}

}  // namespace

void ProfilerInit() {
    if (samplerMade) return;
    target = threadGetCurHandle();
    // (the code segment holding this function starts at the .nro's first byte: .text is the image's first segment)
    MemoryInfo info{};
    u32 page = 0;
    svcQueryMemory(&info, &page, u64(&ProfilerInit));
    base = info.addr;
    if (R_FAILED(threadCreate(&sampler, Run, nullptr, nullptr, 0x8000, 0x2A, 1)) || R_FAILED(threadStart(&sampler))) {
        Log("profiler: no sampling thread");
        return;
    }
    samplerMade = true;
}

void ProfilerTarget(Handle thread) {
    if (thread != INVALID_HANDLE) target = thread;
}

void ProfilerStart() {
    mutexLock(&lock);
    counts.clear(), slowCounts.clear(), frame.clear();
    total = outside = slowTotal = 0;
    mutexUnlock(&lock);
    sampling = true;
}

void ProfilerStop() { sampling = false; }

void ProfilerShutdown() {
    if (!samplerMade) return;
    sampling = false, quit = true;
    threadWaitForExit(&sampler);
    threadClose(&sampler);
    samplerMade = false;
}

void ProfilerFrame(bool slow) {
    if (sampling.load()) frameEnd = slow ? 2 : 1;
}

void ProfilerReport(const char* label, u32 blocks) {
    mutexLock(&lock);
    const std::unordered_map<u64, u32> all = counts, slow = slowCounts;
    const u32 n = total, out = outside, ns = slowTotal;
    const u64 last = lastOutside;
    mutexUnlock(&lock);
    Report(label, all, n, out, last, blocks);
    if (ns) Report((std::string(label) + "-slow").c_str(), slow, ns, 0, 0, blocks);
}

}  // namespace fut::nx
