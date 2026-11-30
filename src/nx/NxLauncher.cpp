// The disc search; see NxLauncher.h.
#include "nx/NxLauncher.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <vector>

namespace fut::nx {

std::string FindDisc(const std::function<bool(const std::string&, std::string&)>& check, std::string& error) {
    namespace sfs = std::filesystem;
    std::vector<std::string> candidates{std::string(kHomeDir) + "/game"};
    std::vector<std::string> isos;
    std::error_code ec;
    for (const auto& entry : sfs::directory_iterator(kHomeDir, ec)) {
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".iso" && entry.is_regular_file(ec)) isos.push_back(entry.path().string());
    }
    std::sort(isos.begin(), isos.end());              // (directory order on FAT32 is creation order: make it stable)
    candidates.insert(candidates.end(), isos.begin(), isos.end());
    error.clear();
    for (const std::string& c : candidates) {
        std::string why;
        if (check(c, why)) return c;
        error += c + ": " + why + "\n";
    }
    return {};
}

}  // namespace fut::nx
