// Keyboard / mouse: type_text, press_hotkey, scroll
#include <windows.h>
#include <algorithm>
#include <map>
#include <sstream>

#include "tools/builtin.h"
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

}  // namespace

void register_input_tools(Registry& r) {
    r.add({"type_text", "Type text into the active window as if typed on the keyboard. Newlines press Enter.",
           schema_object({{"text", prop_string("The text to type")}}, {"text"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::wstring w = widen(a.value("text", ""));
               if (w.empty()) return "Error: nothing to type";
               if (w.size() > 2000) return "Error: text too long (max 2000 characters)";
               std::vector<INPUT> batch;
               auto flush = [&] {
                   if (!batch.empty()) { SendInput((UINT)batch.size(), batch.data(), sizeof(INPUT)); batch.clear(); Sleep(15); }
               };
               for (wchar_t c : w) {
                   if (c == L'\r') continue;
                   if (c == L'\n') {
                       batch.push_back(key_input(VK_RETURN, true, false));
                       batch.push_back(key_input(VK_RETURN, false, false));
                   } else {
                       INPUT d{}, u{};
                       d.type = u.type = INPUT_KEYBOARD;
                       d.ki.wScan = u.ki.wScan = c;
                       d.ki.dwFlags = KEYEVENTF_UNICODE;
                       u.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                       batch.push_back(d);
                       batch.push_back(u);
                   }
                   if (batch.size() >= 60) flush();
               }
               flush();
               return "Typed " + std::to_string(w.size()) + " characters";
           },
           nullptr});

    r.add({"press_hotkey", "Press a keyboard shortcut or key, e.g. 'ctrl+s', 'alt+tab', 'win+d', 'ctrl+shift+t', 'enter', 'f5'.",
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
           nullptr});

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
               SendInput(1, &in, sizeof(INPUT));
               return "Scrolled " + d + " " + std::to_string(amount);
           },
           nullptr});
}

}  // namespace vc::tools
