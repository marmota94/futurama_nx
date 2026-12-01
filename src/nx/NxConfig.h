// The user's settings: sdmc:/switch/futurama_nx/config.ini, `key = value` lines, `#` or `;` comment lines. A missing
// file or key is the default. Set keeps the rest of the file as it was (comments, unknown keys, their order), so the
// trainer's changes never lose what the user wrote.
//   aspect = 16:9 | 4:3      the canvas's shape (default 16:9); read once at start, before App::Init
#pragma once

#include <string>
#include <vector>

namespace fut::nx {

inline constexpr const char* kDefaultAspect = "16:9";

class Config {
public:
    // Reads config.ini (false if there is none: every key is then its default).
    bool Load();
    // Writes the lines back (false if the file could not be written; logged).
    bool Save() const;
    // The value of `key`, or `fallback` if the key is missing.
    std::string Get(const std::string& key, const std::string& fallback) const;
    // Replaces the key's line (its first one), or adds `key = value` at the end.
    void Set(const std::string& key, const std::string& value);

private:
    std::vector<std::string> lines_;                  // (the file as read, without line ends)
};

// An aspect "w:h" as a ratio, clamped to 4:3 .. 32:9 as upstream's --aspect (0 if the text is not one).
double ParseAspect(const std::string& text);
// The canvas width for an aspect: round(480 x aspect) rounded to even (640 at 4:3, 854 at 16:9).
unsigned CanvasWidth(double aspect);

}  // namespace fut::nx
