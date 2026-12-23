#pragma once
#ifdef _WIN32
#include <windows.h>
#endif

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace vc {

// UTF-8 <-> wide string conversion (UTF-16 on Windows, UTF-32 elsewhere). Portable code prefers narrow paths.
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);

// Paths to and from wide text. On macOS/Linux this goes through UTF-8: the standard library's own conversion depends on
// the C locale there and fails on anything but ASCII in some versions.
inline std::wstring wide(const std::filesystem::path& p) {
#ifdef _WIN32
    return p.wstring();
#else
    return widen(p.native());
#endif
}
inline std::filesystem::path to_path(const std::wstring& s) {
#ifdef _WIN32
    return s;
#else
    return narrow(s);
#endif
}

// Per-user data directory (created on demand):
//   Windows %LOCALAPPDATA%\VoiceController
//   macOS   ~/Library/Application Support/VoiceController
//   Linux   $XDG_DATA_HOME/VoiceController or ~/.local/share/VoiceController
// The VC_DATA_DIR environment variable overrides it on every OS (used by tests and sandboxes).
const std::filesystem::path& app_dir();

// Pure path computation behind app_dir(), exposed so each OS rule can be tested on any host.
enum class HostOs { Windows, MacOS, Linux };
std::filesystem::path app_dir_for(HostOs os, const std::string& home, const std::string& xdg_data_home,
                                  const std::string& local_app_data);

std::filesystem::path exe_path();
std::filesystem::path install_exe_path();
bool running_from_install_dir();

// printf-style UTF-8 logging to <app_dir>/logs/voicecontroller.log
void log(const char* fmt, ...);

#ifdef _WIN32
// Run a callable on the UI thread (the thread that owns the main message window).
void set_ui_window(HWND hwnd);
HWND ui_window();
void ui_post(std::function<void()> fn);
constexpr UINT WM_VC_RUN = WM_APP + 1;  // lParam = new std::function<void()>*
#endif

std::string to_lower(std::string s);
std::string trim(const std::string& s);
std::string url_encode(const std::string& s);
std::string hex(const unsigned char* data, size_t n);
bool read_text_file(const std::filesystem::path& p, std::string& out);
bool write_text_file(const std::filesystem::path& p, const std::string& data);

// Semantic version compare: <0 if a<b, 0 if equal, >0 if a>b. Accepts a leading 'v'.
int compare_versions(const std::string& a, const std::string& b);

}  // namespace vc
