#include "posix/env_path.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>

namespace vc::platform {

std::string augmented_path(const std::string& path, const std::vector<std::string>& extra) {
    std::string out = path;
    for (const auto& dir : extra) {
        if ((":" + out + ":").find(":" + dir + ":") != std::string::npos) continue;
        if (!out.empty()) out += ':';
        out += dir;
    }
    return out;
}

std::vector<std::string> user_bin_dirs(const std::string& home) {
    std::vector<std::string> dirs;
#ifdef __APPLE__
    dirs = {"/opt/homebrew/bin", "/usr/local/bin"};
#else
    dirs = {"/usr/local/bin", "/snap/bin"};
#endif
    if (!home.empty())
        for (const char* sub : {"/.local/bin", "/.cargo/bin"}) dirs.push_back(home + sub);
    return dirs;
}

void add_user_bin_dirs() {
    const char* home = std::getenv("HOME");
    const char* path = std::getenv("PATH");
    std::vector<std::string> present;
    std::error_code ec;
    for (const auto& d : user_bin_dirs(home ? home : ""))
        if (std::filesystem::is_directory(d, ec)) present.push_back(d);
    const std::string joined = augmented_path(path && *path ? path : "/usr/bin:/bin", present);
    setenv("PATH", joined.c_str(), 1);
}

}  // namespace vc::platform
