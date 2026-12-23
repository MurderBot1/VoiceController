// X11: the window manager's _NET_ACTIVE_WINDOW (XGetInputFocus without one). Native Wayland windows cannot be seen by
// any client, so there the result is empty.
#include "posix/foreground.h"

#ifdef VC_HAVE_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <cstdlib>
#include <fstream>
#include <mutex>
#endif

namespace vc::platform {

#ifdef VC_HAVE_X11
namespace {

int ignore_errors(Display*, XErrorEvent*) { return 0; }  // the window may close while we are reading it

std::string property(Display* d, Window w, const char* name, unsigned long* number = nullptr) {
    Atom type = 0;
    int format = 0;
    unsigned long count = 0, left = 0;
    unsigned char* data = nullptr;
    std::string out;
    if (XGetWindowProperty(d, w, XInternAtom(d, name, False), 0, 1024, False, AnyPropertyType, &type, &format, &count,
                           &left, &data) != Success || !data)
        return out;
    if (format == 8) out.assign(reinterpret_cast<char*>(data), count);
    else if (format == 32 && count && number) *number = *reinterpret_cast<unsigned long*>(data);
    XFree(data);
    return out;
}

}  // namespace

Foreground foreground_window() {
    static std::mutex mu;  // the error handler is process-wide
    std::lock_guard<std::mutex> lk(mu);
    Foreground f;
    Display* d = XOpenDisplay(nullptr);
    if (!d) return f;
    auto previous = XSetErrorHandler(ignore_errors);
    const Window root = DefaultRootWindow(d);
    unsigned long active = 0;
    property(d, root, "_NET_ACTIVE_WINDOW", &active);
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    if (!active && !(wayland && *wayland)) {
        Window focus = 0;
        int revert = 0;
        XGetInputFocus(d, &focus, &revert);
        if (focus > PointerRoot && focus != root) active = focus;
    }
    if (active) {
        const Window w = static_cast<Window>(active);
        f.window = active;
        f.title = property(d, w, "_NET_WM_NAME");
        if (f.title.empty()) f.title = property(d, w, "WM_NAME");
        unsigned long pid = 0;
        property(d, w, "_NET_WM_PID", &pid);
        if (pid) {
            std::ifstream comm("/proc/" + std::to_string(pid) + "/comm");
            std::getline(comm, f.process);
        }
        XWindowAttributes a{};
        Window child = 0;
        int x = 0, y = 0;
        if (XGetWindowAttributes(d, w, &a) && XTranslateCoordinates(d, w, root, 0, 0, &x, &y, &child)) {
            f.x = x;
            f.y = y;
            f.width = a.width;
            f.height = a.height;
        }
    }
    XSync(d, False);
    XSetErrorHandler(previous);
    XCloseDisplay(d);
    return f;
}
#else
Foreground foreground_window() { return {}; }  // built without the X11 development files
#endif

}  // namespace vc::platform
