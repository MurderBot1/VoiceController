#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace vc::tools {

struct WindowInfo {
    HWND hwnd;
    std::string title;
    std::string process;  // e.g. "notepad.exe"
};

std::string window_title(HWND h);
std::string process_name_of(HWND h);
// Visible, titled, non-cloaked top-level windows (what the user would see in Alt+Tab).
std::vector<WindowInfo> list_top_windows();
// Case-insensitive substring match on title or process name. Returns best match or nullptr-equivalent (hwnd == nullptr).
WindowInfo find_window(const std::string& query);
void force_foreground(HWND h);

// Runs a process hidden, captures stdout+stderr (truncated), kills it after timeout_ms.
struct ProcResult { bool started = false; bool timed_out = false; unsigned long exit_code = 0; std::string output; };
ProcResult run_process_capture(const std::wstring& command_line, int timeout_ms, size_t max_output = 4000);

std::string clip(const std::string& s, size_t n);

}  // namespace vc::tools
