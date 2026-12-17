#pragma once
#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace vc {

std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);

// %LOCALAPPDATA%\VoiceController (created on demand).
const std::filesystem::path& app_dir();
std::filesystem::path exe_path();
std::filesystem::path install_exe_path();
bool running_from_install_dir();

// printf-style UTF-8 logging to %LOCALAPPDATA%\VoiceController\logs\voicecontroller.log
void log(const char* fmt, ...);

// Run a callable on the UI thread (the thread that owns the main message window).
void set_ui_window(HWND hwnd);
HWND ui_window();
void ui_post(std::function<void()> fn);
constexpr UINT WM_VC_RUN = WM_APP + 1;  // lParam = new std::function<void()>*

std::string to_lower(std::string s);
std::string trim(const std::string& s);
std::string url_encode(const std::string& s);
std::string hex(const unsigned char* data, size_t n);
bool read_text_file(const std::filesystem::path& p, std::string& out);
bool write_text_file(const std::filesystem::path& p, const std::string& data);

// Semantic version compare: <0 if a<b, 0 if equal, >0 if a>b. Accepts a leading 'v'.
int compare_versions(const std::string& a, const std::string& b);

}  // namespace vc
