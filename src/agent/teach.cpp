#include "agent/teach.h"

#include <algorithm>

#include "agent/memory.h"
#include "tools/app_logic.h"
#include "util.h"

namespace vc::teach {
using tools::json;

namespace {
bool same_field(const Target& a, const Target& b) {
    return a.app == b.app && a.window_class == b.window_class && a.role == b.role && a.name == b.name;
}
bool is_text_field(const std::string& role) { return role == "textbox" || role == "document" || role == "dropdown"; }
std::string str(const json& j, const char* k) {
    return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
}
bool utf8_continuation(const std::string& s, size_t i) { return i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80; }
}  // namespace

Typed typed_segment(const std::string& before, const std::string& after) {
    size_t limit = std::min(before.size(), after.size()), head = 0, tail = 0;
    while (head < limit && before[head] == after[head]) ++head;
    while (head > 0 && (utf8_continuation(after, head) || utf8_continuation(before, head))) --head;  // whole characters only
    while (tail < limit - head && before[before.size() - 1 - tail] == after[after.size() - 1 - tail]) ++tail;
    while (tail > 0 && utf8_continuation(after, after.size() - tail)) --tail;
    Typed out;
    out.text = after.substr(head, after.size() - head - tail);
    out.replaced = !before.empty() && head == 0 && tail == 0;
    return out;
}

std::string clip_name(const std::string& name) { return name.size() > 80 ? name.substr(0, 77) + "..." : name; }

void Session::note(const std::string& text) {
    if (std::find(notes_.begin(), notes_.end(), text) == notes_.end()) notes_.push_back(text);
}

bool Session::skip(const Target& t) {
    if (t.blocked) return true;
    if (!t.password) return false;
    note("A password field was skipped. Type the password yourself when the routine runs.");
    return true;
}

bool Session::add(const Target& t, json args) {
    if (full()) { note("Only the first " + std::to_string(routines::kMaxSteps) + " steps were kept."); return false; }
    std::string app = t.app, window = t.window, cls = t.window_class;
    if (t.popup && !steps_.empty()) {  // replay searches that window and its open menus
        app = str(steps_.back().args, "app");
        window = str(steps_.back().args, "window");
        cls = str(steps_.back().args, "window_class");
    }
    args["app"] = app;
    if (!window.empty()) args["window"] = window;
    if (!cls.empty()) args["window_class"] = cls;
    if (!t.role.empty()) args["role"] = t.role;
    if (!t.name.empty()) args["name"] = clip_name(t.name);
    for (auto& [k, v] : args.items())
        if (v.is_string() && memory::looks_like_secret(v.get<std::string>())) {
            note("A step containing something that looks like a secret was left out.");
            return false;
        }
    steps_.push_back({"ui_step", std::move(args)});
    return true;
}

void Session::focus(const Target& t, const std::string& value) {
    if (field_.active && field_.dirty) {
        if (same_field(field_.target, t)) return;  // keep the original reference
        commit(false);
    }
    field_ = {};
    if (t.blocked || t.password || !is_text_field(t.role)) return;  // a password field's content is not even held in memory
    field_ = {t, value, value, true, false, false};
}

void Session::typing(const Target& t, const std::string& value) {
    if (skip(t)) { flush(); return; }
    if (tools::app::is_terminal_process(t.app)) { note("Typing into a terminal is not recorded."); return; }
    if (!field_.active || !same_field(field_.target, t)) {
        focus(t, value);  // nothing to compare with: only what comes after this can be recorded
        if (!field_.active) note("Typing into a control whose text cannot be read was not recorded.");
        else note("The first keys typed into a field may be missing: check the text.");
        field_.dirty = field_.active;
        return;
    }
    field_.latest = value;
    field_.dirty = true;
}

void Session::paste() {
    if (field_.active) field_.pasted = field_.dirty = true;
    else note("Pasting is not recorded.");
}

void Session::commit(bool submit) {
    Field f = std::move(field_);
    field_ = {};
    if (!f.active || !f.dirty) return;
    if (f.pasted) { note("Text in a field that was pasted into is not recorded."); return; }
    Typed typed = typed_segment(f.before, f.latest);
    if (typed.text.empty()) return;
    if (typed.text.size() > kMaxText) { note("A very long text was not recorded."); return; }
    json args = {{"action", "type"}, {"value", typed.text}};
    if (typed.replaced) args["clear"] = "true";
    if (submit) args["submit"] = "true";
    add(f.target, std::move(args));
}

void Session::flush() { commit(false); }

void Session::enter(const Target& focused) {
    if (field_.active && field_.dirty && same_field(field_.target, focused)) { commit(true); return; }
    flush();
    if (!skip(focused)) add(focused, {{"action", "key"}, {"keys", "enter"}});
}

void Session::shortcut(const Target& focused, const std::string& keys) {
    if (skip(focused)) { flush(); return; }
    // Editing shortcuts inside a text field are part of the typing, not steps.
    if (is_text_field(focused.role) && (keys == "ctrl+a" || keys == "ctrl+c" || keys == "ctrl+x" || keys == "ctrl+z" || keys == "ctrl+y" ||
                                        keys == "ctrl+backspace" || keys == "ctrl+delete"))
        return;
    if (keys == "ctrl+v" || keys == "shift+insert") { paste(); return; }
    flush();
    Target t = focused;
    t.role.clear();  // a shortcut goes to the window, not to one control
    t.name.clear();
    add(t, {{"action", "key"}, {"keys", keys}});
}

void Session::click(const Target& t, Click kind) {
    flush();
    if (skip(t)) return;
    if (t.role.empty() || (t.name.empty() && !is_text_field(t.role))) {
        note("A click on something without a name was not recorded.");
        return;
    }
    const char* action = kind == Click::Double ? "double" : kind == Click::Right ? "right" : "click";
    // The first half of a double click was already recorded as a click.
    if (kind == Click::Double && !steps_.empty()) {
        json& last = steps_.back().args;
        if (str(last, "action") == "click" && str(last, "name") == clip_name(t.name) && str(last, "role") == t.role) {
            last["action"] = "double";
            return;
        }
    }
    add(t, {{"action", action}});
}

std::string describe_step(const json& a) {
    std::string action = str(a, "action"), name = str(a, "name"), app = str(a, "app");
    std::string control = str(a, "role");
    if (!name.empty()) control += " \"" + name + "\"";
    if (app.size() > 4 && to_lower(app.substr(app.size() - 4)) == ".exe") app.resize(app.size() - 4);
    std::string where = " in " + app;
    if (action == "type")
        return "Type \"" + str(a, "value") + "\" into " + control + where + (str(a, "clear") == "true" ? ", replacing its text" : "") +
               (str(a, "submit") == "true" ? ", then press Enter" : "");
    if (action == "key") return "Press " + str(a, "keys") + where;
    const char* verb = action == "double" ? "Double-click " : action == "right" ? "Right-click " : "Click ";
    return verb + control + where;
}

std::string review_text(const Session& s) {
    std::string out;
    for (size_t i = 0; i < s.steps().size(); ++i) out += std::to_string(i + 1) + ". " + describe_step(s.steps()[i].args) + "\n";
    if (out.empty()) out = "Nothing was recorded.\n";
    if (!s.notes().empty()) out += "\nLeft out on purpose:\n";
    for (auto& n : s.notes()) out += "- " + n + "\n";
    return out;
}

bool key_needs_approval(const std::string& keys, const std::string& role, const std::string& name, const std::string& process) {
    if (tools::app::is_terminal_process(process)) return true;
    if (keys == "enter") {
        for (const char* w : {"search", "find", "filter", "address"})
            if ((role == "textbox" || role == "dropdown") && tools::app::has_word(name, w)) return false;
        return true;
    }
    for (const char* k : {"escape", "ctrl+a", "ctrl+c", "ctrl+f", "ctrl+l", "ctrl+n", "ctrl+s", "ctrl+t", "ctrl+z", "ctrl+tab",
                          "ctrl+shift+tab", "alt+left", "alt+right", "f5"})
        if (keys == k) return false;
    return true;  // anything else may close, delete or send something
}

}  // namespace vc::teach
