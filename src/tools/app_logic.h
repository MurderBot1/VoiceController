#pragma once
// Platform-independent decisions behind the app_* tools (element picking and what needs the user's approval).
#include <cctype>
#include <string>
#include <vector>

#include "util.h"

namespace vc::tools::app {

// True when `text` contains `word` (lower case, may be several words) on word boundaries.
inline bool has_word(const std::string& text, const std::string& word) {
    std::string t = to_lower(text);
    auto alnum = [](char c) { return std::isalnum((unsigned char)c) != 0; };
    for (size_t p = t.find(word); p != std::string::npos; p = t.find(word, p + 1)) {
        bool left = p == 0 || !alnum(t[p - 1]);
        bool right = p + word.size() >= t.size() || !alnum(t[p + word.size()]);
        if (left && right) return true;
    }
    return false;
}

// Labels of controls that delete, send, install, spend, run or shut down something.
inline bool is_risky_label(const std::string& label) {
    std::string l;
    for (char c : label) if (c != '&') l += c;  // "&Delete" mnemonics
    for (const char* w : {"delete", "remove", "send", "install", "uninstall", "shut down", "shutdown", "restart", "reboot",
                          "sign out", "log off", "log out", "format", "erase", "discard", "submit", "post", "publish", "buy",
                          "pay", "purchase", "place order", "checkout", "run", "execute", "empty", "reset", "wipe", "overwrite",
                          "replace", "don't save", "dont save", "recycle bin", "trash", "unsubscribe", "transfer"})
        if (has_word(l, w)) return true;
    return false;
}

// "Yes" / "OK" are only as harmless as the question they answer: check the dialog's text too.
inline bool click_needs_approval(const std::string& label, const std::string& dialog_text) {
    if (is_risky_label(label)) return true;
    std::string l;
    for (char c : to_lower(trim(label))) if (c != '&') l += c;
    for (const char* a : {"yes", "ok", "okay", "continue", "confirm", "accept", "allow", "proceed", "yes to all"})
        if (l == a) return is_risky_label(dialog_text);
    return false;
}

inline bool is_terminal_process(const std::string& process) {
    std::string p = to_lower(process);
    for (const char* t : {"cmd.exe", "powershell.exe", "pwsh.exe", "windowsterminal.exe", "conhost.exe", "openconsole.exe",
                          "wsl.exe", "bash.exe", "mintty.exe", "alacritty.exe", "wezterm-gui.exe",
                          // macOS / Linux (Linux truncates process names to 15 characters)
                          "terminal", "iterm2", "warp", "ghostty", "gnome-terminal-", "konsole", "xterm", "uxterm", "kitty",
                          "alacritty", "wezterm-gui", "foot", "xfce4-terminal", "tilix", "terminator", "qterminal",
                          "lxterminal", "mate-terminal", "urxvt", "st", "ptyxis", "kgx"})
        if (p == t) return true;
    return false;
}

struct TypeRequest {
    std::string role, name, process, text, existing;  // existing = current content of the field
    bool submit = false, clear = false;
};

// Typing needs approval when it can run a command, send something, or wipe a lot of existing text.
inline bool type_needs_approval(const TypeRequest& r) {
    if (is_terminal_process(r.process)) return true;
    bool search = false;
    for (const char* w : {"search", "find", "filter", "address"})
        if (has_word(r.name, w)) search = true;
    bool enter = r.submit || (r.role != "document" && r.text.find('\n') != std::string::npos);
    if (enter && !search) return true;
    if (r.clear && (r.role == "document" || r.existing.size() > 200 || r.existing.find('\n') != std::string::npos)) return true;
    return false;
}

// ---- blind keyboard input (type_text / press_hotkey): the same rules, applied to whatever has the focus -------------
struct InputContext {
    unsigned long long window = 0;  // identifies the window in front (0 = unknown)
    std::string process, title;
    std::string role, name;         // focused control, "" when the app or platform does not tell
    std::string dialog_text;        // only filled when the window in front is a dialog
    bool password = false, own_window = false;
};

enum class InputVerdict { Allow, Confirm, Refuse };

// Terminals, including one embedded in an editor (VS Code names it "Terminal 1, ...").
inline bool in_terminal(const InputContext& c) {
    return is_terminal_process(c.process) || to_lower(c.name).rfind("terminal", 0) == 0;
}

inline InputVerdict judge_text(const InputContext& c, const std::string& text) {
    if (c.own_window || c.password) return InputVerdict::Refuse;
    TypeRequest r;
    r.role = c.role;
    r.name = c.name;
    r.process = c.process;
    for (char ch : text) r.text += ch == '\r' ? '\n' : ch;
    if (in_terminal(c) || type_needs_approval(r)) return InputVerdict::Confirm;
    // Outside a text box, letters are dialog shortcuts and a space presses the focused button.
    bool editing = c.role == "textbox" || c.role == "document" || c.role == "dropdown";
    bool activates = r.text.find_first_of(" \n") != std::string::npos;
    if (!editing && (is_risky_label(c.dialog_text) || (activates && click_needs_approval(c.name, c.dialog_text))))
        return InputVerdict::Confirm;
    if (r.text.find("\t ") != std::string::npos) return InputVerdict::Confirm;  // moves to a button and presses it
    return InputVerdict::Allow;
}

// `keys` as given to press_hotkey, e.g. "ctrl+shift+v".
inline InputVerdict judge_hotkey(const InputContext& c, const std::string& keys) {
    bool ctrl = false, meta = false, alt = false, shift = false;
    std::string key, rest = to_lower(keys);
    while (!rest.empty()) {
        size_t plus = rest.find('+');
        std::string t = trim(rest.substr(0, plus));
        rest = plus == std::string::npos ? std::string() : rest.substr(plus + 1);
        if (t.empty()) continue;
        if (t == "ctrl" || t == "control") ctrl = true;
        else if (t == "win" || t == "windows" || t == "super" || t == "cmd" || t == "command" || t == "meta") meta = true;
        else if (t == "alt" || t == "option") alt = true;
        else if (t == "shift") shift = true;
        else key = t == "return" ? "enter" : t == "del" ? "delete" : t;
    }
    if (c.own_window) return InputVerdict::Refuse;

    bool command = ctrl || meta;
    bool character = !command && !alt && (key.size() == 1 || key == "space" || key == "plus" || key == "minus");
    bool paste = (command && key == "v") || (shift && key == "insert");
    if (c.password && (character || paste)) return InputVerdict::Refuse;

    bool terminal = in_terminal(c);
    if (terminal && (character || paste || key == "enter" || (ctrl && (key == "m" || key == "j" || key == "o"))))
        return InputVerdict::Confirm;

    bool text_box = c.role == "textbox" || c.role == "dropdown";
    bool editing = text_box || c.role == "document";
    bool risky_dialog = is_risky_label(c.dialog_text);
    // A control we know something about (not a text box, not an unidentified area).
    bool control = !editing && !c.role.empty() && c.role != "element";
    auto confirm_if = [](bool b) { return b ? InputVerdict::Confirm : InputVerdict::Allow; };

    if (key == "enter") {
        if (control) return confirm_if(risky_dialog || click_needs_approval(c.name, c.dialog_text));
        if (c.role == "document") return confirm_if(command || alt || risky_dialog);  // ctrl+enter sends mail
        TypeRequest r;  // text box or unidentified: Enter submits, except in a search / address box
        r.role = c.role;
        r.name = c.name;
        r.submit = true;
        return confirm_if(risky_dialog || type_needs_approval(r));
    }
    if (!terminal) {
        bool erase = key == "delete" || (command && key == "backspace") || (command && key == "d" && control);
        if (erase && (!editing || (command && shift))) return InputVerdict::Confirm;
    }
    if (!editing) {
        if (key == "space" && !command && control && click_needs_approval(c.name, c.dialog_text)) return InputVerdict::Confirm;
        if (!command && (character || (alt && key.size() == 1)) && risky_dialog) return InputVerdict::Confirm;
    }
    return InputVerdict::Allow;
}

// Picks a control by its number (1-based, `id` > 0) or by name (exact match first, then substring). Returns the index or -1.
inline int pick_element(const std::vector<std::string>& names, int id, const std::string& text, std::string* err, int* matches) {
    if (matches) *matches = 1;
    if (names.empty()) { *err = "No snapshot yet: call app_snapshot first."; return -1; }
    if (id != 0) {
        if (id < 1 || id > (int)names.size()) { *err = "No control [" + std::to_string(id) + "] in the last snapshot."; return -1; }
        return id - 1;
    }
    std::string q = to_lower(trim(text));
    if (q.empty()) { *err = "Give the control number (id) from app_snapshot, or its text."; return -1; }
    int exact = -1, partial = -1, n = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string l = to_lower(names[i]);
        if (l == q && exact < 0) exact = (int)i;
        if (l.find(q) != std::string::npos) { ++n; if (partial < 0) partial = (int)i; }
    }
    int pick = exact >= 0 ? exact : partial;
    if (pick < 0) { *err = "No control matches '" + q + "'. Call app_snapshot (optionally with filter)."; return -1; }
    if (matches) *matches = n;
    return pick;
}

}  // namespace vc::tools::app
