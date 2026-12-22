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
                          "wsl.exe", "bash.exe", "mintty.exe", "alacritty.exe", "wezterm-gui.exe"})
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
