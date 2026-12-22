// Keyboard / mouse: type_text, press_hotkey, scroll
#include <windows.h>
#include <objbase.h>  // WIN32_LEAN_AND_MEAN leaves these out; uiautomation.h needs them
#include <algorithm>
#include <map>
#include <sstream>

#include "input/win_hotkey.h"
#include "tools/builtin.h"
#include "tools/cancel.h"
#include "tools/input_guard.h"
#include "tools/uia_common.h"
#include "tools/win_util.h"
#include "util.h"

namespace vc::tools {
namespace {

bool vk_for_token(const std::string& t, WORD* vk, bool* extended) {
    static const std::map<std::string, int> named = {
        {"enter", VK_RETURN}, {"return", VK_RETURN}, {"tab", VK_TAB}, {"esc", VK_ESCAPE}, {"escape", VK_ESCAPE},
        {"space", VK_SPACE}, {"backspace", VK_BACK}, {"delete", VK_DELETE}, {"del", VK_DELETE}, {"insert", VK_INSERT},
        {"home", VK_HOME}, {"end", VK_END}, {"pageup", VK_PRIOR}, {"pgup", VK_PRIOR}, {"pagedown", VK_NEXT}, {"pgdn", VK_NEXT},
        {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT}, {"printscreen", VK_SNAPSHOT},
        {"prtsc", VK_SNAPSHOT}, {"ctrl", VK_CONTROL}, {"control", VK_CONTROL}, {"shift", VK_SHIFT}, {"alt", VK_MENU},
        {"win", VK_LWIN}, {"windows", VK_LWIN}, {"super", VK_LWIN}, {"cmd", VK_LWIN}, {"plus", VK_OEM_PLUS}, {"minus", VK_OEM_MINUS},
    };
    auto it = named.find(t);
    if (it != named.end()) {
        *vk = (WORD)it->second;
        *extended = (*vk == VK_UP || *vk == VK_DOWN || *vk == VK_LEFT || *vk == VK_RIGHT || *vk == VK_HOME || *vk == VK_END ||
                     *vk == VK_PRIOR || *vk == VK_NEXT || *vk == VK_INSERT || *vk == VK_DELETE || *vk == VK_LWIN);
        return true;
    }
    *extended = false;
    if (t.size() >= 2 && t[0] == 'f') {
        int n = atoi(t.c_str() + 1);
        if (n >= 1 && n <= 24) { *vk = (WORD)(VK_F1 + n - 1); return true; }
    }
    if (t.size() == 1) {
        SHORT s = VkKeyScanW((wchar_t)t[0]);
        if (s != -1) { *vk = (WORD)(s & 0xFF); return true; }
    }
    return false;
}

INPUT key_input(WORD vk, bool down, bool ext) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
    return in;
}

bool is_modifier(WORD vk) { return vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN; }

// ---- what is in front (for the input guard) ---------------------------------------------------------------------
std::wstring class_of(HWND h) {
    wchar_t cls[64] = L"";
    GetClassNameW(h, cls, 64);
    std::wstring s = cls;
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

HWND win32_focus(HWND window) {
    GUITHREADINFO gi{sizeof(gi)};
    return GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &gi) ? gi.hwndFocus : nullptr;
}

uia::ComPtr<IUIAutomationElement> focused(IUIAutomation* ua) {
    uia::ComPtr<IUIAutomationElement> e;
    if (ua) ua->GetFocusedElement(&e);
    return e;
}

bool focus_is_password(IUIAutomation* ua, HWND window) {
    HWND h = win32_focus(window);  // classic edit controls, also when UI Automation gets no answer
    if (h && class_of(h).find(L"edit") != std::wstring::npos && (GetWindowLongW(h, GWL_STYLE) & ES_PASSWORD)) return true;
    auto e = focused(ua);
    BOOL pw = FALSE;
    return e && SUCCEEDED(e->get_CurrentIsPassword(&pw)) && pw;
}

const char* role_name(CONTROLTYPEID t) {
    switch (t) {
    case UIA_EditControlTypeId: return "textbox";
    case UIA_DocumentControlTypeId: return "document";
    case UIA_ComboBoxControlTypeId: return "dropdown";
    case UIA_ButtonControlTypeId: case UIA_SplitButtonControlTypeId: return "button";
    case UIA_HyperlinkControlTypeId: return "link";
    case UIA_CheckBoxControlTypeId: return "checkbox";
    case UIA_RadioButtonControlTypeId: return "radio";
    case UIA_MenuItemControlTypeId: return "menuitem";
    case UIA_TabItemControlTypeId: return "tab";
    case UIA_ListItemControlTypeId: case UIA_ListControlTypeId: return "item";
    case UIA_TreeItemControlTypeId: case UIA_TreeControlTypeId: return "treeitem";
    case UIA_DataItemControlTypeId: case UIA_DataGridControlTypeId: return "row";
    default: return "element";
    }
}

// The fixed text of a dialog (what its "Yes" / "OK" answers).
std::string dialog_text(IUIAutomation* ua, HWND window) {
    uia::ComPtr<IUIAutomationElement> root;
    uia::ComPtr<IUIAutomationElementArray> all;
    std::string out = window_title(window) + "\n";
    auto cond = ua ? uia::type_cond(ua, UIA_TextControlTypeId) : nullptr;
    if (!cond || FAILED(ua->ElementFromHandle(window, &root)) || !root ||
        FAILED(root->FindAll(TreeScope_Descendants, cond.Get(), &all)) || !all)
        return out;
    int n = 0;
    all->get_Length(&n);
    for (int i = 0; i < n && out.size() < 1000; ++i) {
        uia::ComPtr<IUIAutomationElement> e;
        BSTR b = nullptr;
        if (SUCCEEDED(all->GetElement(i, &e)) && e && SUCCEEDED(e->get_CurrentName(&b))) out += uia::take_bstr(b) + "\n";
    }
    return out;
}

app::InputContext look_at_front() {
    app::InputContext c;
    HWND fg = GetForegroundWindow();
    if (!fg) return c;
    c.window = reinterpret_cast<uintptr_t>(fg);
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    c.own_window = pid == GetCurrentProcessId();
    c.process = process_name_of(fg);
    c.title = window_title(fg);

    uia::CoScope co;
    auto ua = uia::automation();
    uia::ComPtr<IUIAutomation2> ua2;  // do not hang on an unresponsive app
    if (ua && SUCCEEDED(ua.As(&ua2))) {
        ua2->put_ConnectionTimeout(1000);
        ua2->put_TransactionTimeout(1000);
    }
    c.password = focus_is_password(ua.Get(), fg);
    if (auto e = focused(ua.Get())) {
        CONTROLTYPEID type = 0;
        e->get_CurrentControlType(&type);
        c.role = role_name(type);
        BSTR b = nullptr;
        if (SUCCEEDED(e->get_CurrentName(&b))) c.name = trim(uia::take_bstr(b));
    }
    // Multi-line editors built on classic controls report "edit" or "pane": Enter there is just a new line.
    if (HWND h = win32_focus(fg)) {
        std::wstring cls = class_of(h);
        bool multiline = (cls == L"edit" || cls.rfind(L"richedit", 0) == 0) && (GetWindowLongW(h, GWL_STYLE) & ES_MULTILINE);
        if (multiline || cls == L"scintilla") c.role = "document";
    }
    if (class_of(fg) == L"#32770" || GetWindow(fg, GW_OWNER)) c.dialog_text = dialog_text(ua.Get(), fg);
    return c;
}

}  // namespace

void register_input_tools(Registry& r) {
    const InputProbe probe{look_at_front, [](const app::InputContext& c) {
                               force_foreground(reinterpret_cast<HWND>((uintptr_t)c.window));
                               Sleep(200);
                           }};

    r.add(guard_input({"type_text", "Type text into the active window as if typed on the keyboard. Newlines press Enter.",
           schema_object({{"text", prop_string("The text to type")}}, {"text"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::wstring w = widen(a.value("text", ""));
               if (w.empty()) return "Error: nothing to type";
               if (w.size() > 2000) return "Error: text too long (max 2000 characters)";
               uia::CoScope co;
               auto ua = uia::automation();
               HWND window = GetForegroundWindow();
               auto still_ok = [&] {
                   return GetForegroundWindow() == window && !cancel_requested() && !focus_is_password(ua.Get(), window);
               };
               if (!uia::send_text(w, still_ok)) return "Error: stopped typing (cancelled or the focus moved).";
               return "Typed " + std::to_string(w.size()) + " characters";
           },
           nullptr}, "text", true, probe));

    r.add(guard_input({"press_hotkey", "Press a keyboard shortcut or key, e.g. 'ctrl+s', 'alt+tab', 'win+d', 'ctrl+shift+t', 'enter', 'f5'.",
           schema_object({{"keys", prop_string("Keys joined with '+', e.g. ctrl+c")}}, {"keys"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string spec = to_lower(a.value("keys", ""));
               std::vector<std::pair<WORD, bool>> mods;
               std::pair<WORD, bool> key{(WORD)0, false};
               bool have_key = false;
               std::stringstream ss(spec);
               std::string tok;
               while (std::getline(ss, tok, '+')) {
                   tok = trim(tok);
                   if (tok.empty()) continue;
                   WORD vk = 0;
                   bool ext = false;
                   if (!vk_for_token(tok, &vk, &ext)) return "Error: unknown key '" + tok + "'";
                   if (is_modifier(vk)) mods.push_back({vk, ext});
                   else { key = {vk, ext}; have_key = true; }
               }
               if (!have_key && mods.empty()) return "Error: no keys given";
               std::vector<INPUT> in;
               for (auto& m : mods) in.push_back(key_input(m.first, true, m.second));
               if (have_key) {
                   in.push_back(key_input(key.first, true, key.second));
                   in.push_back(key_input(key.first, false, key.second));
               }
               for (auto it = mods.rbegin(); it != mods.rend(); ++it) in.push_back(key_input(it->first, false, it->second));
               SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
               return "Pressed " + spec;
           },
           nullptr}, "keys", false, probe));

    r.add({"scroll", "Scroll the mouse wheel in the active window.",
           schema_object({{"direction", prop_enum("Scroll direction", {"up", "down", "left", "right"})},
                          {"amount", prop_int("Number of wheel notches (default 3)")}},
                         {"direction"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string d = a.value("direction", "down");
               int amount = std::clamp(a.value("amount", 3), 1, 50);
               INPUT in{};
               in.type = INPUT_MOUSE;
               bool horiz = d == "left" || d == "right";
               in.mi.dwFlags = horiz ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL;
               int sign = (d == "up" || d == "right") ? 1 : -1;
               in.mi.mouseData = (DWORD)(sign * WHEEL_DELTA * amount);
               in.mi.dwExtraInfo = win_hotkey::kReplayMarker;
               SendInput(1, &in, sizeof(INPUT));
               return "Scrolled " + d + " " + std::to_string(amount);
           },
           nullptr});
}

}  // namespace vc::tools
