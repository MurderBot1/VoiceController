#pragma once
// Teach by doing: turns what the user did (controls clicked, text that appeared in fields, shortcuts) into routine
// steps that the `ui_step` tool can replay. Portable and free of OS calls so it can be tested with made-up events;
// the recorder that observes real input is tools/teach_win.cpp. Nothing here is logged.
#include <string>
#include <vector>

#include "agent/routines.h"

namespace vc::teach {

constexpr int kMaxSeconds = 180;     // a recording stops by itself
constexpr size_t kMaxText = 500;     // longest text kept for one field

// A control the user acted on.
struct Target {
    std::string app;           // process name, e.g. "notepad.exe"
    std::string window;        // window title
    std::string window_class;
    std::string role, name;    // as app_snapshot names them
    bool password = false;
    bool blocked = false;      // elevated, protected or VoiceController's own: ignored entirely
    bool popup = false;        // open menu / drop-down list: belongs to the window of the previous step
};

enum class Click { Left, Double, Right };

// What one typing session added to a field. `replaced` = the old content is gone completely.
struct Typed {
    std::string text;
    bool replaced = false;
};
Typed typed_segment(const std::string& before, const std::string& after);

std::string clip_name(const std::string& name);  // the same shortening app_snapshot applies

class Session {
public:
    // The focused field and its content while nothing has been typed into it yet (the reference for what gets typed).
    void focus(const Target& t, const std::string& value);
    // The focused field's content after a keystroke. Without an earlier focus() for it nothing can be recorded.
    void typing(const Target& t, const std::string& value);
    void paste();                                 // Ctrl+V: pasted content is never stored
    void flush();                                 // focus is leaving the field (Tab, click, end of recording)
    void enter(const Target& focused);            // Enter: submits the typed text, or is a step of its own
    void shortcut(const Target& focused, const std::string& keys);  // e.g. "ctrl+s", "escape"
    void click(const Target& t, Click kind);

    bool full() const { return steps_.size() >= routines::kMaxSteps; }
    const std::vector<routines::Step>& steps() const { return steps_; }
    const std::vector<std::string>& notes() const { return notes_; }  // what was deliberately left out, and why

private:
    struct Field {
        Target target;
        std::string before, latest;
        bool active = false, dirty = false, pasted = false;
    };
    bool add(const Target& t, tools::json args);
    void note(const std::string& text);
    bool skip(const Target& t);  // blocked or password: records nothing (and says so)
    void commit(bool submit);

    Field field_;
    std::vector<routines::Step> steps_;
    std::vector<std::string> notes_;
};

// One line per step for the review window and confirmation prompts.
std::string describe_step(const tools::json& args);
std::string review_text(const Session& s);

// Whether replaying a shortcut needs the user's approval. `role`/`name` describe the focused control.
bool key_needs_approval(const std::string& keys, const std::string& role, const std::string& name, const std::string& process);

}  // namespace vc::teach
