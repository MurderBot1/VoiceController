#include "tools/win_util.h"

#include <dwmapi.h>

#include <algorithm>

#include "input/win_hotkey.h"
#include "util.h"

#pragma comment(lib, "dwmapi.lib")

namespace vc::tools {

std::string window_title(HWND h) {
    wchar_t buf[512] = {};
    GetWindowTextW(h, buf, ARRAYSIZE(buf));
    return narrow(buf);
}

std::string process_name_of(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    std::string name;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &n)) name = narrow(std::filesystem::path(path).filename().wstring());
        CloseHandle(p);
    }
    return name;
}

std::vector<WindowInfo> list_top_windows() {
    std::vector<WindowInfo> out;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto* v = reinterpret_cast<std::vector<WindowInfo>*>(lp);
            if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) != nullptr) return TRUE;
            if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
            BOOL cloaked = FALSE;
            DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (cloaked) return TRUE;
            std::string t = window_title(h);
            if (t.empty()) return TRUE;
            v->push_back({h, t, process_name_of(h)});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

WindowInfo find_window(const std::string& query) {
    std::string q = to_lower(query);
    WindowInfo best{nullptr, "", ""};
    int best_score = 0;
    for (auto& w : list_top_windows()) {
        std::string t = to_lower(w.title), p = to_lower(w.process);
        std::string pbase = p.size() > 4 && p.substr(p.size() - 4) == ".exe" ? p.substr(0, p.size() - 4) : p;
        int score = 0;
        if (pbase == q || p == q) score = 3;
        else if (t == q) score = 3;
        else if (t.find(q) != std::string::npos) score = 2;
        else if (pbase.find(q) != std::string::npos || q.find(pbase) != std::string::npos) score = 1;
        if (score > best_score) { best_score = score; best = w; }
    }
    return best;
}

void force_foreground(HWND h) {
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    // A lone Alt press and release puts a window with a menu bar into menu mode, where typed letters run menu
    // commands instead of reaching the focused control. So: send no keys unless needed, and never a bare Alt.
    if (GetForegroundWindow() != h) SetForegroundWindow(h);
    if (GetForegroundWindow() != h) {
        auto key = [](WORD vk, DWORD flags) {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.dwFlags = flags;
            in.ki.dwExtraInfo = win_hotkey::kReplayMarker;
            SendInput(1, &in, sizeof(INPUT));
        };
        // A synthetic Alt press lets SetForegroundWindow succeed from a background process. The unassigned key
        // pressed before Alt is released keeps that from counting as an Alt tap in whichever window gets it.
        key(VK_MENU, 0);
        SetForegroundWindow(h);
        key(0xE8, 0);
        key(0xE8, KEYEVENTF_KEYUP);
        key(VK_MENU, KEYEVENTF_KEYUP);
    }
    BringWindowToTop(h);
}

std::string clip(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

ProcResult run_process_capture(const std::wstring& cmdline, int timeout_ms, size_t max_output) {
    ProcResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdline;
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return r; }
    r.started = true;
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            DWORD got = 0;
            if (ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got && r.output.size() < max_output * 2)
                r.output.append(buf, got);
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
            // drain remaining
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
                DWORD got = 0;
                if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) break;
                if (r.output.size() < max_output * 2) r.output.append(buf, got);
            }
            break;
        }
        if (GetTickCount64() > deadline) { TerminateProcess(pi.hProcess, 1); r.timed_out = true; break; }
    }
    GetExitCodeProcess(pi.hProcess, &r.exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    r.output = clip(trim(r.output), max_output);
    return r;
}

}  // namespace vc::tools
