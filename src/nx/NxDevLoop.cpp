// The dev loop; see NxDevLoop.h. The receiving side of the netloader protocol, as hbmenu's common/netloader.c
// (loadnro): name length, name, file length (int32 LE each), response 0, the file as zlib chunks (int32 size, at
// most 16 KB each), response 0, then the command line (int32 length, NUL-separated arguments).
#include "nx/NxDevLoop.h"

#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <switch.h>
#include <zlib.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace fut::nx {
namespace {

constexpr u16 kPort = 28280;                      // (NXLINK_SERVER_PORT)
constexpr u32 kChunk = 16 * 1024;                 // (ZLIB_CHUNK: nxlink's largest compressed chunk)

std::thread worker;
std::atomic<bool> stop{false};
std::atomic<bool> pending{false};
std::string receivedPath;                         // (set before `pending`: the .nro to replace by its .part)

bool RecvAll(int fd, void* out, size_t size) {
    auto* p = static_cast<u8*>(out);
    while (size) {
        const ssize_t n = recv(fd, p, size, 0);
        if (n <= 0) return false;
        p += n;
        size -= size_t(n);
    }
    return true;
}

bool SendInt(int fd, s32 v) { return send(fd, &v, 4, 0) == 4; }

// Only .nro files inside the port's own folder: the name nxlink -p sends ("futurama_nx/futurama_nx.nro"), relative
// to sdmc:/switch/ as hbmenu takes it.
bool SafeName(const std::string& name) {
    const std::string prefix = "futurama_nx/";
    return name.compare(0, prefix.size(), prefix) == 0 && name.find("..") == std::string::npos &&
           name.find('\\') == std::string::npos && name.size() > 4 &&
           name.compare(name.size() - 4, 4, ".nro") == 0;
}

// The file's chunks inflated into f.
bool Inflate(int fd, std::FILE* f) {
    z_stream z{};
    if (inflateInit(&z) != Z_OK) return false;
    std::vector<u8> in(kChunk), out(kChunk);
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        u32 size = 0;
        if (!RecvAll(fd, &size, 4) || size == 0 || size > kChunk || !RecvAll(fd, in.data(), size)) break;
        z.next_in = in.data();
        z.avail_in = size;
        do {
            z.next_out = out.data();
            z.avail_out = kChunk;
            ret = inflate(&z, Z_NO_FLUSH);
            if (ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) {
                inflateEnd(&z);
                return false;
            }
            const size_t have = kChunk - z.avail_out;
            if (std::fwrite(out.data(), 1, have, f) != have) {
                inflateEnd(&z);
                return false;
            }
        } while (z.avail_out == 0);
    }
    inflateEnd(&z);
    return ret == Z_STREAM_END;
}

// One nxlink transfer; true when the build was written and set as the next load.
bool Receive(int fd, const sockaddr_in& remote) {
    s32 nameLen = 0, fileLen = 0;
    if (!RecvAll(fd, &nameLen, 4) || nameLen <= 0 || nameLen > 255) return false;
    std::string name(size_t(nameLen), '\0');
    if (!RecvAll(fd, name.data(), name.size()) || !RecvAll(fd, &fileLen, 4)) return false;
    if (!SafeName(name)) {
        Log("devloop: refused %s (only futurama_nx/*.nro)", name.c_str());
        SendInt(fd, -1);
        return false;
    }
    const std::string path = "sdmc:/switch/" + name;
    const std::string part = path + ".part";      // (a broken transfer leaves the current build in place)
    std::FILE* f = std::fopen(part.c_str(), "wb");
    if (!SendInt(fd, f ? 0 : -1) || !f) {
        if (f) std::fclose(f);
        return false;
    }
    Log("devloop: receiving %s (%d bytes) from %s", path.c_str(), fileLen, inet_ntoa(remote.sin_addr));
    const bool ok = Inflate(fd, f);
    const long written = std::ftell(f);
    std::fclose(f);
    if (!ok || written != fileLen) {
        Log("devloop: transfer failed (%ld of %d bytes)", written, fileLen);
        std::remove(part.c_str());
        return false;
    }
    if (!SendInt(fd, 0)) {
        std::remove(part.c_str());
        return false;
    }

    // the command line: the .nro's own path first, nxlink's arguments, then the host for nxlinkStdio, as hbmenu's
    // launcher passes them (libnx runtime/nxlink.c reads the last argument "%08x_NXLINK_")
    s32 cmdLen = 0;
    std::string args = "\"" + path + "\"";
    if (RecvAll(fd, &cmdLen, 4) && cmdLen > 0 && cmdLen < 2048) {
        std::vector<char> cmd(size_t(cmdLen) + 1, '\0');
        if (RecvAll(fd, cmd.data(), size_t(cmdLen))) {
            for (size_t i = 0; i < size_t(cmdLen);) {
                const size_t n = std::strlen(&cmd[i]);
                if (n) args += " \"" + std::string(&cmd[i], n) + "\"";
                i += n + 1;
            }
        }
    }
    char host[24];
    std::snprintf(host, sizeof host, " %08x_NXLINK_", unsigned(remote.sin_addr.s_addr));
    args += host;
    const Result rc = envSetNextLoad(path.c_str(), args.c_str());
    if (R_FAILED(rc)) {
        Log("devloop: envSetNextLoad failed: 0x%x", rc);
        return false;
    }
    Log("devloop: next load %s", args.c_str());
    receivedPath = path;                          // (replaced by DevLoopInstall, once the app's romfs is closed)
    return true;
}

void Run() {
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) {
        Log("devloop: socket failed");
        return;
    }
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(kPort);
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(listener, 2) != 0) {
        Log("devloop: port %u not available", kPort);
        close(listener);
        return;
    }
    Log("devloop: waiting for nxlink on port %u", kPort);
    while (!stop) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(listener, &set);
        timeval tv{0, 200 * 1000};                // (200 ms: DevLoopStop is not kept waiting)
        if (select(listener + 1, &set, nullptr, nullptr, &tv) <= 0) continue;
        sockaddr_in remote{};
        socklen_t len = sizeof remote;
        const int fd = accept(listener, reinterpret_cast<sockaddr*>(&remote), &len);
        if (fd < 0) continue;
        timeval timeout{10, 0};                   // (a client that stops sending does not hold the loop)
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        const bool ok = Receive(fd, remote);
        shutdown(fd, SHUT_WR);
        close(fd);
        if (ok) {
            pending = true;
            break;
        }
    }
    close(listener);
}

}  // namespace

DevLoopConfig ReadDevLoopConfig() {
    DevLoopConfig config;
    std::FILE* f = std::fopen((std::string(kHomeDir) + "/devloop.txt").c_str(), "r");
    if (!f) return config;
    config.enabled = true;
    double seconds = 0;
    if (std::fscanf(f, "%lf", &seconds) == 1 && seconds > 0) config.waitSeconds = seconds;
    std::fclose(f);
    return config;
}

void DevLoopStart() {
    if (worker.joinable()) return;
    stop = false;
    worker = std::thread(Run);
}

void DevLoopStop() {
    stop = true;
    if (worker.joinable()) worker.join();
}

bool DevLoopPending() { return pending; }

bool DevLoopInstall() {
    if (!pending) return false;
    const std::string part = receivedPath + ".part";
    std::remove(receivedPath.c_str());            // (FAT: rename does not replace)
    if (std::rename(part.c_str(), receivedPath.c_str()) != 0) {
        Log("devloop: %s not replaced by its .part (still open?)", receivedPath.c_str());
        return false;
    }
    return true;
}

}  // namespace fut::nx
