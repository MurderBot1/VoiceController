#include "input/mouse_hook.h"

#include <atomic>
#include <future>
#include <thread>

#include "util.h"

namespace vc::mouse_hook {
namespace {

constexpr ULONG_PTR kReplayMarker = 0x56434D4B;  // "VCMK"
constexpr UINT_PTR kRehookTimer = 1;

HWND g_target = nullptr;
UINT g_msg = 0;
std::atomic<int> g_mask{1};  // bit0 = XButton1, bit1 = XButton2
std::atomic<bool> g_suppress{true};
std::atomic<bool> g_swallowed[3] = {false, false, false};
HHOOK g_hook = nullptr;
std::thread g_thread;
DWORD g_thread_id = 0;

LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp == WM_XBUTTONDOWN || wp == WM_XBUTTONUP)) {
        auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lp);
        if (info->dwExtraInfo != kReplayMarker) {
            int btn = HIWORD(info->mouseData) == XBUTTON1 ? 1 : (HIWORD(info->mouseData) == XBUTTON2 ? 2 : 0);
            if (btn) {
                bool down = (wp == WM_XBUTTONDOWN);
                if (!down && g_swallowed[btn].exchange(false)) {
                    PostMessageW(g_target, g_msg, 0, btn);
                    return 1;
                }
                if (g_mask.load() & (1 << (btn - 1))) {
                    if (down) {
                        if (g_suppress.load()) g_swallowed[btn] = true;
                        PostMessageW(g_target, g_msg, 1, btn);
                        if (g_suppress.load()) return 1;
                    } else {
                        PostMessageW(g_target, g_msg, 0, btn);
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void install() {
    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, proc, GetModuleHandleW(nullptr), 0);
    if (!g_hook) log("mouse hook install failed: %lu", GetLastError());
}

}  // namespace

void configure(const std::string& button, bool suppress) {
    int mask = button == "xbutton2" ? 2 : (button == "both" ? 3 : 1);
    g_mask = mask;
    g_suppress = suppress;
}

bool start(HWND target, UINT msg) {
    if (g_thread.joinable()) return true;
    g_target = target;
    g_msg = msg;
    std::promise<bool> ready;
    auto fut = ready.get_future();
    g_thread = std::thread([&ready] {
        g_thread_id = GetCurrentThreadId();
        MSG m;
        PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // create the queue
        install();
        ready.set_value(g_hook != nullptr);
        // Windows silently drops a low-level hook whose callback ever stalls; re-install periodically.
        SetTimer(nullptr, kRehookTimer, 60 * 1000, nullptr);
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            if (m.message == WM_TIMER && m.wParam == kRehookTimer) install();
            else { TranslateMessage(&m); DispatchMessageW(&m); }
        }
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    });
    return fut.get();
}

void stop() {
    if (!g_thread.joinable()) return;
    PostThreadMessageW(g_thread_id, WM_QUIT, 0, 0);
    g_thread.join();
}

void replay_click(int xbutton) {
    INPUT in[2] = {};
    for (int i = 0; i < 2; ++i) {
        in[i].type = INPUT_MOUSE;
        in[i].mi.mouseData = xbutton == 2 ? XBUTTON2 : XBUTTON1;
        in[i].mi.dwFlags = i == 0 ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        in[i].mi.dwExtraInfo = kReplayMarker;
    }
    SendInput(2, in, sizeof(INPUT));
}

}  // namespace vc::mouse_hook
