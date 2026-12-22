#include "tools/uia_common.h"

#include <objbase.h>

#include <algorithm>
#include <mutex>
#include <vector>

#include "input/win_hotkey.h"
#include "util.h"

namespace vc::tools::uia {

CoScope::CoScope() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
    static std::once_flag once;
    std::call_once(once, [] {
        CO_MTA_USAGE_COOKIE cookie{};
        (void)CoIncrementMTAUsage(&cookie);
    });
}

ComPtr<IUIAutomation> automation() {
    ComPtr<IUIAutomation> ua;
    CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ua));
    return ua;
}

std::string take_bstr(BSTR b) {
    if (!b) return {};
    std::string s = narrow(std::wstring(b, SysStringLen(b)));
    SysFreeString(b);
    return s;
}

ComPtr<IUIAutomationCondition> type_cond(IUIAutomation* ua, CONTROLTYPEID t) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = (LONG)t;
    ComPtr<IUIAutomationCondition> c;
    ua->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &c);
    return c;
}

const char* role_of(CONTROLTYPEID t) {
    switch (t) {
    case UIA_ButtonControlTypeId: case UIA_SplitButtonControlTypeId: return "button";
    case UIA_HyperlinkControlTypeId: return "link";
    case UIA_EditControlTypeId: return "textbox";
    case UIA_DocumentControlTypeId: return "document";
    case UIA_CheckBoxControlTypeId: return "checkbox";
    case UIA_RadioButtonControlTypeId: return "radio";
    case UIA_ComboBoxControlTypeId: return "dropdown";
    case UIA_MenuItemControlTypeId: return "menuitem";
    case UIA_TabItemControlTypeId: return "tab";
    case UIA_ListItemControlTypeId: return "item";
    case UIA_TreeItemControlTypeId: return "treeitem";
    case UIA_DataItemControlTypeId: return "row";
    case UIA_SliderControlTypeId: return "slider";
    case UIA_SpinnerControlTypeId: return "spinner";
    case UIA_HeaderItemControlTypeId: return "header";
    default: return "element";
    }
}

bool is_elevated(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return true;
    bool elevated = true;
    HANDLE token = nullptr;
    if (OpenProcessToken(p, TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION e{};
        DWORD n = 0;
        if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &n)) elevated = e.TokenIsElevated != 0;
        CloseHandle(token);
    }
    CloseHandle(p);
    return elevated;
}

void key_event(WORD vk, bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    in.ki.dwExtraInfo = win_hotkey::kReplayMarker;
    SendInput(1, &in, sizeof(in));
}

void key_combo(WORD mod, WORD key) {
    key_event(mod, true);
    key_event(key, true);
    key_event(key, false);
    key_event(mod, false);
}

bool send_text(const std::wstring& w, const std::function<bool()>& still_ok) {
    std::vector<INPUT> batch;
    auto flush = [&] {
        if (batch.empty()) return true;
        if (still_ok && !still_ok()) return false;
        SendInput((UINT)batch.size(), batch.data(), sizeof(INPUT));
        batch.clear();
        Sleep(10);
        return true;
    };
    for (wchar_t c : w) {
        if (c == L'\r') continue;
        INPUT d{}, u{};
        d.type = u.type = INPUT_KEYBOARD;
        if (c == L'\n') {
            d.ki.wVk = u.ki.wVk = VK_RETURN;
            u.ki.dwFlags = KEYEVENTF_KEYUP;
        } else {
            d.ki.wScan = u.ki.wScan = c;
            d.ki.dwFlags = KEYEVENTF_UNICODE;
            u.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        }
        d.ki.dwExtraInfo = u.ki.dwExtraInfo = win_hotkey::kReplayMarker;
        batch.push_back(d);
        batch.push_back(u);
        // Tab and Enter can move the focus (e.g. onto a password field): check again right after them.
        if ((batch.size() >= 60 || c == L'\t' || c == L'\n') && !flush()) return false;
    }
    return flush();
}

void mouse_move(int x, int y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)((x - vx) * 65535.0 / std::max(1, vw - 1) + 0.5);
    in.mi.dy = (LONG)((y - vy) * 65535.0 / std::max(1, vh - 1) + 0.5);
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    in.mi.dwExtraInfo = win_hotkey::kReplayMarker;
    SendInput(1, &in, sizeof(INPUT));
}

void mouse_button(Button b, bool down) {
    bool right = (b == Button::Right) != (GetSystemMetrics(SM_SWAPBUTTON) != 0);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = right ? (down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP) : (down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP);
    in.mi.dwExtraInfo = win_hotkey::kReplayMarker;
    SendInput(1, &in, sizeof(INPUT));
}

void mouse_click_at(int x, int y, Button b, int count) {
    mouse_move(x, y);
    Sleep(40);
    for (int i = 0; i < count; ++i) {
        if (i) Sleep(60);
        mouse_button(b, true);
        mouse_button(b, false);
    }
}

}  // namespace vc::tools::uia
