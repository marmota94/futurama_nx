// The Switch stand-in for platform/sdl/Launcher.h: fixed paths on the SD card instead of a file dialog.
//   sdmc:/switch/futurama_nx/game/           the extracted disc (default.xbe, *.img, video/, ...), tried first
//   sdmc:/switch/futurama_nx/*.iso           else the first disc image found
#pragma once

#include <functional>
#include <string>

namespace fut::nx {

inline constexpr const char* kHomeDir = "sdmc:/switch/futurama_nx";

// The disc source to open (empty if none passes check; error then says what was tried).
std::string FindDisc(const std::function<bool(const std::string&, std::string&)>& check, std::string& error);

}  // namespace fut::nx
