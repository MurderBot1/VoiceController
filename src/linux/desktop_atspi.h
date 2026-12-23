#pragma once
// The AT-SPI accessibility tree of desktop apps, spoken directly over D-Bus with GDBus (no libatspi). Works on X11 and
// Wayland. Without GLib/GIO everything reports "unavailable".
#include <string>
#include <vector>

#include "posix/desktop.h"

namespace vc::desk::atspi {

struct Ref {
    std::string bus, path;
};
struct Frame {  // a top-level window as its app exposes it
    Ref ref;
    int pid = 0;
    std::string app, title;
    bool active = false, dialog = false;
};

bool ready(std::string* err);
std::vector<Frame> frames();
std::vector<Element> elements(const Ref& frame);
std::string static_text(const Ref& frame, size_t max);
bool focused(const Ref& frame, Element* out);
bool element_at(const Ref& frame, int x, int y, Element* out);
std::string value(const Element& e);
bool alive(const Element& e);
bool press(const Element& e);
bool focus(const Element& e);
bool grab_focus(const Ref& ref);

// AT-SPI role and state bits -> the role names app_snapshot uses ("element" = not a control).
std::string role_for(unsigned role, bool editable, bool multi_line, const std::string& process);

}  // namespace vc::desk::atspi
