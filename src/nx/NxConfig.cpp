// config.ini; see NxConfig.h.
#include "nx/NxConfig.h"

#include "nx/NxLauncher.h"
#include "nx/NxLog.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fut::nx {
namespace {

std::string Path() { return std::string(kHomeDir) + "/config.ini"; }

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// The key of a `key = value` line, its value in `value` (empty for a comment, a blank line or a line without `=`).
std::string KeyOf(const std::string& line, std::string* value) {
    const std::string t = Trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') return {};
    const size_t eq = t.find('=');
    if (eq == std::string::npos) return {};
    if (value) *value = Trim(t.substr(eq + 1));
    return Trim(t.substr(0, eq));
}

}  // namespace

bool Config::Load() {
    lines_.clear();
    std::FILE* f = std::fopen(Path().c_str(), "r");
    if (!f) return false;
    std::string line;
    for (int c; (c = std::fgetc(f)) != EOF;) {
        if (c == '\n') lines_.push_back(line), line.clear();
        else if (c != '\r') line += char(c);          // (a file written on Windows: CRLF)
    }
    if (!line.empty()) lines_.push_back(line);
    std::fclose(f);
    return true;
}

bool Config::Save() const {
    std::FILE* f = std::fopen(Path().c_str(), "w");
    if (!f) {
        Log("config: %s could not be written", Path().c_str());
        return false;
    }
    for (const std::string& line : lines_) std::fprintf(f, "%s\n", line.c_str());
    std::fclose(f);
    return true;
}

std::string Config::Get(const std::string& key, const std::string& fallback) const {
    std::string value;
    for (const std::string& line : lines_)
        if (KeyOf(line, &value) == key) return value;
    return fallback;
}

void Config::Set(const std::string& key, const std::string& value) {
    const std::string line = key + " = " + value;
    for (std::string& l : lines_)
        if (KeyOf(l, nullptr) == key) {
            l = line;
            return;
        }
    lines_.push_back(line);
}

double ParseAspect(const std::string& text) {
    unsigned w = 0, h = 0;
    if (std::sscanf(text.c_str(), "%u:%u", &w, &h) != 2 || !w || !h) return 0;
    return std::clamp(double(w) / h, 4.0 / 3.0, 32.0 / 9.0);
}

unsigned CanvasWidth(double aspect) { return unsigned(std::lround(480.0 * aspect / 2.0) * 2); }

}  // namespace fut::nx
