// Built-in tools do their work with code inside the app, not by running programs the user may or may not have. This
// reads the tool sources: a new place that starts a program fails here. Add it to the list below only when starting a
// program is what the tool is for (opening something, the user's own commands, plugins).
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <string>

#include "test.h"

namespace fs = std::filesystem;

TEST(builtin_tools_start_no_helper_programs) {
    // file -> how many lines may start something, and what for
    const std::map<std::string, int> allowed = {
        {"apps.cpp", 1},           // open_app
        {"capture_tools.cpp", 1},  // open the picture just taken
        {"dev_tools.cpp", 2},      // the user's editor and their build/test command
        {"file_manage.cpp", 1},    // open_path
        {"plugins.cpp", 2},        // the user's plugin tools
        {"shell.cpp", 1},          // run_powershell
        {"web.cpp", 1},            // open a URL
        {"win_util.cpp", 2},       // the capture helper itself (used by shell.cpp)
        {"win_util.h", 1},
    };
    const std::regex launch(
        R"((CreateProcess\w*|ShellExecute\w*|WinExec|_w?popen|_wsystem|std::system|run_process\w*|launch_detached|posix_spawn\w*)\s*\()");
    const std::regex helper(R"rx((powershell(\.exe)?"?,? "?-|winget\.exe|tar\.exe|7z\.exe|unrar\.exe|\bgh\.exe|\bgit\.exe|wmic|netsh|find_program\("(git|gh|winget)"))rx",
                            std::regex::icase);
    size_t files = 0;
    for (const auto& entry : fs::directory_iterator(fs::path(VC_SOURCE_DIR) / "src" / "tools")) {
        const std::string name = entry.path().filename().string();
        // macOS/Linux desktop tools use the system's commands; mcp_client starts the servers the user configured.
        if (name == "portable_tools.cpp" || name == "builtin_unix.cpp" || name == "mcp_client.cpp") continue;
        std::ifstream in(entry.path());
        std::string line;
        int launches = 0;
        ++files;
        while (std::getline(in, line)) {
            if (const size_t c = line.find("//"); c != std::string::npos && line.find('"') > c) line.resize(c);
            if (std::regex_search(line, launch)) ++launches;
            if (name != "shell.cpp" && std::regex_search(line, helper)) {  // shell.cpp is the PowerShell tool
                std::printf("  %s names a helper program: %s\n", name.c_str(), line.c_str());
                ++vctest::failures();
            }
        }
        const auto it = allowed.find(name);
        if (launches > (it == allowed.end() ? 0 : it->second)) {
            std::printf("  %s starts a program in %d places\n", name.c_str(), launches);
            ++vctest::failures();
        }
    }
    CHECK(files > 30);
}
