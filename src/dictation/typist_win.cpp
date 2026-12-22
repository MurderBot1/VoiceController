// Windows Typist: SendInput Unicode typing into the foreground window, with password-field detection.
#include <windows.h>
#include <objbase.h>  // WIN32_LEAN_AND_MEAN leaves these out; uiautomation.h needs them
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <vector>

#include "dictation/dictation.h"
#include "input/win_hotkey.h"
#include "util.h"

namespace vc::dictation {
namespace {

using Microsoft::WRL::ComPtr;

// Classic Win32 edit controls (also covers apps that do not answer UI Automation).
bool win32_password_focus(HWND foreground) {
    GUITHREADINFO gi{sizeof(gi)};
    if (!GetGUIThreadInfo(GetWindowThreadProcessId(foreground, nullptr), &gi) || !gi.hwndFocus) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(gi.hwndFocus, cls, 64);
    std::wstring name = cls;
    for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
    return name.find(L"edit") != std::wstring::npos && (GetWindowLongW(gi.hwndFocus, GWL_STYLE) & ES_PASSWORD) != 0;
}

// UI Automation: browsers, WPF, UWP, Electron... Requires COM on the calling thread.
bool uia_password_focus() {
    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) &&
        FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return false;
    ComPtr<IUIAutomation2> uia2;  // do not hang on an unresponsive app
    if (SUCCEEDED(uia.As(&uia2))) {
        uia2->put_ConnectionTimeout(1000);
        uia2->put_TransactionTimeout(1000);
    }
    ComPtr<IUIAutomationElement> focused;
    BOOL password = FALSE;
    return SUCCEEDED(uia->GetFocusedElement(&focused)) && focused &&
           SUCCEEDED(focused->get_CurrentIsPassword(&password)) && password;
}

bool modifiers_held() {
    for (int vk : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN})
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}

// Every event carries the replay marker so our own hotkey hooks ignore it (a typed character must never look like
// the bound key).
INPUT key(WORD vk, WORD scan, DWORD flags) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scan;
    in.ki.dwFlags = flags;
    in.ki.dwExtraInfo = win_hotkey::kReplayMarker;
    return in;
}

class WinTypist : public Typist {
public:
    std::uint64_t focus_id() override { return reinterpret_cast<std::uint64_t>(GetForegroundWindow()); }

    bool focus_is_password() override {
        HWND fg = GetForegroundWindow();
        return fg && (win32_password_focus(fg) || uia_password_focus());
    }

    bool type(const std::string& utf8, std::string* error) override {
        if (!GetForegroundWindow()) return fail(error, "No window has keyboard focus.");
        // A held Ctrl/Alt/Win would turn the text into shortcuts.
        for (int i = 0; modifiers_held(); ++i) {
            if (i >= 150) return fail(error, "A modifier key (Ctrl, Shift, Alt or Win) is still held down.");
            Sleep(10);
        }
        std::vector<INPUT> batch;
        auto flush = [&] {
            const UINT n = static_cast<UINT>(batch.size());
            const bool ok = !n || SendInput(n, batch.data(), sizeof(INPUT)) == n;
            batch.clear();
            return ok;
        };
        for (wchar_t c : widen(utf8)) {
            if (c == L'\n') {  // Shift+Enter: a line break that does not send the message in chat apps
                batch.push_back(key(VK_SHIFT, 0, 0));
                batch.push_back(key(VK_RETURN, 0, 0));
                batch.push_back(key(VK_RETURN, 0, KEYEVENTF_KEYUP));
                batch.push_back(key(VK_SHIFT, 0, KEYEVENTF_KEYUP));
            } else {
                batch.push_back(key(0, c, KEYEVENTF_UNICODE));
                batch.push_back(key(0, c, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
            }
            if (batch.size() >= 60) {
                if (!flush()) return fail(error, "Windows blocked the input.");
                Sleep(15);
            }
        }
        return flush() || fail(error, "Windows blocked the input.");
    }

private:
    static bool fail(std::string* error, const char* what) {
        if (error) *error = what;
        return false;
    }
};

}  // namespace

std::unique_ptr<Typist> make_typist(tools::Registry&) { return std::make_unique<WinTypist>(); }

}  // namespace vc::dictation
