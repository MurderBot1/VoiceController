#pragma once
// What the macOS/Linux desktop tools need from the operating system: windows, monitors, the accessibility tree and
// synthetic input. Implemented by src/linux/desktop_linux.cpp (X11 + AT-SPI + the RemoteDesktop portal) and
// src/mac/desktop_mac.mm (Accessibility API + CoreGraphics + AppKit). No external programs. Everything above this
// (tools, approval rules, teach by doing) is portable and tested with a fake implementation.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "posix/tools_unix_common.h"
#include "tools/window_layout_logic.h"

namespace vc::desk {

using Box = tools::layout::Box;

struct Window {
    std::uint64_t id = 0;  // stable for the life of the window; 0 = none
    int pid = 0;
    std::string process, title, window_class;
    bool minimized = false, maximized = false, dialog = false;
    bool own = false;        // VoiceController itself
    bool protected_ = false; // another user's (root) or a system security prompt: never automated or recorded
    bool manageable = true;  // false = only visible through accessibility (native Wayland): cannot be moved
    bool popup = false;      // open menu / drop-down
    Box frame;               // visible frame in screen coordinates
    std::shared_ptr<void> native;
};

struct Monitor {
    Box bounds, work;  // work = bounds without panels, dock and menu bar
    bool primary = false;
};

// One control, described with the role names app_snapshot uses on Windows.
struct Element {
    std::string role = "element", name, state;  // state e.g. " (checked)"
    bool password = false, enabled = true, has_rect = false;
    Box rect;
    std::shared_ptr<void> native;
};

enum class MouseButton { Left, Right };
using StillOk = std::function<bool()>;

class Desktop {
public:
    virtual ~Desktop() = default;

    // ---- windows (front to back). `err` explains an empty list that is not just "nothing open".
    virtual std::vector<Window> windows(std::string* err) = 0;
    virtual bool front(Window* out) = 0;
    virtual bool activate(const Window& w, std::string* err) = 0;
    virtual bool minimize(const Window& w, std::string* err) = 0;
    virtual bool maximize(const Window& w, std::string* err) = 0;
    virtual bool restore(const Window& w, std::string* err) = 0;
    virtual bool close(const Window& w, std::string* err) = 0;
    // Makes the visible frame cover `frame` (leaves maximized state first).
    virtual bool place(const Window& w, const Box& frame, std::string* err) = 0;
    virtual std::vector<Monitor> monitors() = 0;  // left to right, then top to bottom
    // Launches an installed application by the name a person would say.
    virtual bool launch(const std::string& name) = 0;

    // ---- accessibility
    virtual bool accessibility(std::string* err) = 0;  // false + reason when it cannot be used at all
    virtual std::vector<Element> elements(const Window& w) = 0;  // visible controls, document order, open menus included
    virtual std::string static_text(const Window& w, size_t max) = 0;  // never password fields
    virtual bool focused(Element* out) = 0;
    virtual bool element_at(int x, int y, Element* out, Window* owner) = 0;  // the control (or nearest ancestor) there
    virtual std::string value(const Element& e) = 0;  // text content; "" for passwords and unreadable
    virtual bool alive(const Element& e) = 0;
    virtual bool press(const Element& e) = 0;  // the control's own action (toggle, select, press, expand)
    virtual bool focus_element(const Element& e) = 0;

    // ---- input
    virtual bool owns_point(const Window& w, int x, int y) = 0;  // nothing else covers it
    virtual bool click(int x, int y, MouseButton b, int count, std::string* err) = 0;
    virtual bool drag(int x0, int y0, int x1, int y1, const StillOk& still_ok, std::string* err) = 0;
    // The next three return "" on success, otherwise the message without the "Error: " prefix.
    virtual std::string key(const tools::uniximpl::Hotkey& h) = 0;
    virtual std::string type(const std::string& utf8, const StillOk& still_ok) = 0;  // '\n' = Enter
    virtual std::string scroll(const tools::uniximpl::ScrollSpec& s) = 0;
};

Desktop& desktop();                          // the platform's implementation
void set_desktop_for_tests(Desktop* d);      // nullptr restores the platform one
std::unique_ptr<Desktop> make_platform_desktop();

// ---- input observation for "watch what I do" (user input only; injected events are skipped) ------------------------
struct InputEvent {
    enum Kind { Click, TypingDown, TypingUp, Enter, Tab, Shortcut } kind;
    int x = 0, y = 0;
    bool right = false;
    std::uint64_t time_ms = 0;
    std::string keys;  // Shortcut only. Typed characters are never reported.
};
// Calls `sink` from a private thread until the returned function is run. Empty result + err when it cannot observe.
std::function<void()> observe_input(std::function<void(const InputEvent&)> sink, std::string* err);

// ---- pure helpers shared by the implementations --------------------------------------------------------------------
// Turns one key press/release of the user into an InputEvent (the same rules as the Windows keyboard hook). `name` is
// the hotkey name ("" = none), `text_key` whether the key alone types text, `meta_name` "win" or "cmd". False = ignore.
bool classify_key(const std::string& name, bool text_key, bool down, bool ctrl, bool alt, bool shift, bool meta,
                  const char* meta_name, InputEvent* out);
// A multi-line text box is a "document" (Enter is a new line) only in known editors; chat apps send on Enter.
bool is_editor_process(const std::string& process);

}  // namespace vc::desk

namespace vc::tools {
void register_desktop_app_tools(Registry& r);     // open/list/focus/action/close
void register_desktop_input_tools(Registry& r);   // type_text, press_hotkey, scroll
void register_desktop_layout_tools(Registry& r);  // list_monitors, move_window, *_layout
void register_desktop_control_tools(Registry& r); // app_*, wait_for_window, ui_step
void register_desktop_teach_tools(Registry& r);   // start_watching, stop_watching
namespace deskimpl {
void set_layout_path_for_tests(const std::string& path);
}
}  // namespace vc::tools
