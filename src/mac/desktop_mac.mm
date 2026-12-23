// The macOS implementation of posix/desktop.h: the Accessibility API for windows and controls, CoreGraphics events for
// input and for watching input, AppKit for applications and screens. No osascript, no external programs.
// Needs the Accessibility permission; watching also needs Input Monitoring.
#include <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>
#include <libproc.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <mutex>
#include <thread>

#include "posix/desktop.h"
#include "util.h"

namespace vc::tools::uniximpl {
std::string mac_app_alias(const std::string& name);
int mac_keycode_for(const std::string& key, uint32_t* flags);
void mac_scroll_values(const ScrollSpec& s, int32_t* vertical, int32_t* horizontal);
}  // namespace vc::tools::uniximpl

namespace vc::desk {
namespace {
using namespace tools::uniximpl;

constexpr const char* kNoAccessibility =
    "Accessibility permission is required (System Settings > Privacy & Security > Accessibility: enable VoiceController).";

// ---- CoreFoundation helpers ---------------------------------------------------------------------------------------
using CF = std::shared_ptr<const void>;
CF own(CFTypeRef r) {
    return r ? CF(r, [](const void* p) { CFRelease(p); }) : CF();
}
CF retain(CFTypeRef r) { return r ? own(CFRetain(r)) : CF(); }
AXUIElementRef ax(const CF& p) { return (AXUIElementRef)p.get(); }

CF attr(AXUIElementRef el, CFStringRef name) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, name, &v) != kAXErrorSuccess) return {};
    return own(v);
}

std::string utf8(CFTypeRef s) {
    if (!s || CFGetTypeID(s) != CFStringGetTypeID()) return {};
    CFIndex max = CFStringGetMaximumSizeForEncoding(CFStringGetLength((CFStringRef)s), kCFStringEncodingUTF8) + 1;
    std::string buf((size_t)max, '\0');
    if (!CFStringGetCString((CFStringRef)s, buf.data(), max, kCFStringEncodingUTF8)) return {};
    buf.resize(std::strlen(buf.c_str()));
    return buf;
}
std::string str(AXUIElementRef el, CFStringRef name) { return utf8(attr(el, name).get()); }

bool flag(AXUIElementRef el, CFStringRef name, bool def) {
    CF v = attr(el, name);
    if (!v || CFGetTypeID(v.get()) != CFBooleanGetTypeID()) return def;
    return CFBooleanGetValue((CFBooleanRef)v.get());
}

int number(AXUIElementRef el, CFStringRef name) {
    CF v = attr(el, name);
    int n = 0;
    if (v && CFGetTypeID(v.get()) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)v.get(), kCFNumberIntType, &n);
    if (v && CFGetTypeID(v.get()) == CFBooleanGetTypeID()) n = CFBooleanGetValue((CFBooleanRef)v.get());
    return n;
}

std::vector<CF> list(AXUIElementRef el, CFStringRef name) {
    std::vector<CF> out;
    CF v = attr(el, name);
    if (!v || CFGetTypeID(v.get()) != CFArrayGetTypeID()) return out;
    CFArrayRef a = (CFArrayRef)v.get();
    for (CFIndex i = 0; i < CFArrayGetCount(a) && i < 500; ++i) {
        CFTypeRef c = CFArrayGetValueAtIndex(a, i);
        if (c && CFGetTypeID(c) == AXUIElementGetTypeID()) out.push_back(retain(c));
    }
    return out;
}

bool frame_of(AXUIElementRef el, Box* out) {
    CF p = attr(el, kAXPositionAttribute), s = attr(el, kAXSizeAttribute);
    CGPoint pt{};
    CGSize sz{};
    if (!p || !s || CFGetTypeID(p.get()) != AXValueGetTypeID() || CFGetTypeID(s.get()) != AXValueGetTypeID()) return false;
    if (!AXValueGetValue((AXValueRef)p.get(), (AXValueType)kAXValueCGPointType, &pt) ||
        !AXValueGetValue((AXValueRef)s.get(), (AXValueType)kAXValueCGSizeType, &sz))
        return false;
    *out = {(int)pt.x, (int)pt.y, (int)(sz.width + 0.5), (int)(sz.height + 0.5)};
    return true;
}

bool set_flag(AXUIElementRef el, CFStringRef name, bool on) {
    return AXUIElementSetAttributeValue(el, name, on ? kCFBooleanTrue : kCFBooleanFalse) == kAXErrorSuccess;
}

bool set_frame(AXUIElementRef el, const Box& b) {
    CGPoint pt = CGPointMake(b.x, b.y);
    CGSize sz = CGSizeMake(b.w, b.h);
    CF p = own(AXValueCreate((AXValueType)kAXValueCGPointType, &pt));
    CF s = own(AXValueCreate((AXValueType)kAXValueCGSizeType, &sz));
    bool moved = AXUIElementSetAttributeValue(el, kAXPositionAttribute, p.get()) == kAXErrorSuccess;
    AXUIElementSetAttributeValue(el, kAXSizeAttribute, s.get());
    AXUIElementSetAttributeValue(el, kAXPositionAttribute, p.get());  // the old size may have limited the first move
    return moved;
}

int pid_of(AXUIElementRef el) {
    pid_t pid = 0;
    return el && AXUIElementGetPid(el, &pid) == kAXErrorSuccess ? pid : 0;
}

std::string process_name(int pid) {
    char name[256] = {};
    proc_name(pid, name, sizeof(name));
    return name;
}

bool is_protected(int pid, const std::string& process) {
    for (const char* p : {"SecurityAgent", "loginwindow", "coreauthd", "ScreenSaverEngine"})
        if (process == p) return true;
    struct proc_bsdinfo info{};
    return proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) == (int)sizeof(info) && info.pbi_uid != getuid();
}

CF app_element(int pid) {
    CF app = own(AXUIElementCreateApplication(pid));
    if (app) AXUIElementSetMessagingTimeout(ax(app), 1.0f);  // do not hang on an unresponsive app
    return app;
}

bool describe_window(const CF& win, int pid, const std::string& process, Window* w) {
    std::string sub = str(ax(win), kAXSubroleAttribute), role = str(ax(win), kAXRoleAttribute);
    if (role != "AXWindow" && role != "AXSheet") return false;
    w->id = (std::uint64_t)CFHash(win.get());
    w->pid = pid;
    w->process = process;
    w->title = str(ax(win), kAXTitleAttribute);
    if (w->title.empty()) w->title = process;
    w->window_class = sub;
    w->dialog = role == "AXSheet" || sub == "AXDialog" || sub == "AXSystemDialog";
    w->minimized = flag(ax(win), kAXMinimizedAttribute, false);
    w->own = pid == getpid();
    w->protected_ = is_protected(pid, process);
    frame_of(ax(win), &w->frame);
    w->native = std::const_pointer_cast<void>(win);
    return true;
}

CF window_of(const Window& w) { return std::static_pointer_cast<const void>(w.native); }

// ---- controls ------------------------------------------------------------------------------------------------------
std::string role_for(AXUIElementRef el, const std::string& role, const std::string& process, bool* password) {
    std::string sub = str(el, kAXSubroleAttribute);
    *password = sub == "AXSecureTextField";
    if (role == "AXButton" || role == "AXMenuButton" || role == "AXDisclosureTriangle") return "button";
    if (role == "AXLink") return "link";
    if (role == "AXTextField") return "textbox";
    if (role == "AXTextArea") return is_editor_process(process) ? "document" : "textbox";  // chat apps send on Enter
    if (role == "AXCheckBox") return "checkbox";
    if (role == "AXRadioButton") return sub == "AXTabButton" ? "tab" : "radio";
    if (role == "AXPopUpButton" || role == "AXComboBox") return "dropdown";
    if (role == "AXMenuItem" || role == "AXMenuBarItem") return "menuitem";
    if (role == "AXTab") return "tab";
    if (role == "AXSlider") return "slider";
    if (role == "AXIncrementor") return "spinner";
    if (role == "AXRow") return sub == "AXOutlineRow" ? "treeitem" : "row";
    return "element";
}

std::string first_text(AXUIElementRef el, int depth) {
    if (str(el, kAXRoleAttribute) == "AXStaticText") return str(el, kAXValueAttribute);
    if (depth > 3) return {};
    for (auto& k : list(el, kAXChildrenAttribute))
        if (std::string s = first_text(ax(k), depth + 1); !s.empty()) return s;
    return {};
}

Element describe(const CF& el, const std::string& process) {
    Element e;
    AXUIElementRef a = ax(el);
    std::string role = str(a, kAXRoleAttribute);
    e.role = role_for(a, role, process, &e.password);
    e.native = std::const_pointer_cast<void>(el);
    if (e.role == "element") return e;
    e.enabled = flag(a, kAXEnabledAttribute, true);
    e.name = trim(str(a, kAXTitleAttribute));
    if (e.name.empty()) e.name = trim(str(a, kAXDescriptionAttribute));
    if (e.name.empty()) {
        CF label = attr(a, kAXTitleUIElementAttribute);
        if (label && CFGetTypeID(label.get()) == AXUIElementGetTypeID()) e.name = trim(str(ax(label), kAXValueAttribute));
    }
    if (e.name.empty() && e.role == "textbox") e.name = trim(str(a, CFSTR("AXPlaceholderValue")));
    if (e.name.empty() && (e.role == "row" || e.role == "treeitem")) e.name = trim(first_text(a, 0));
    if (e.role == "checkbox") e.state = number(a, kAXValueAttribute) == 1 ? " (checked)" : " (unchecked)";
    else if (((e.role == "radio" || e.role == "tab") && number(a, kAXValueAttribute) == 1) ||
             ((e.role == "row" || e.role == "treeitem") && flag(a, kAXSelectedAttribute, false)))
        e.state = " (selected)";
    e.has_rect = frame_of(a, &e.rect);
    return e;
}

bool overlaps(const Box& a, const Box& b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }

// Depth-first over what lies inside `view`. `visit` returns false to stop.
template <class F>
bool walk(const CF& el, const Box* view, int depth, int* visited, F&& visit) {
    if (depth > 40 || ++*visited > 3000) return true;
    Box b;
    if (view && depth > 0 && frame_of(ax(el), &b) && b.w > 0 && b.h > 0 && !overlaps(b, *view)) return true;
    if (!visit(el)) return false;
    for (auto& k : list(ax(el), kAXChildrenAttribute))
        if (!walk(k, view, depth + 1, visited, visit)) return false;
    return true;
}

CF focused_element() {
    CF system = own(AXUIElementCreateSystemWide());
    return attr(ax(system), kAXFocusedUIElementAttribute);
}

std::vector<Monitor> screen_list() {
    std::vector<Monitor> out;
    @autoreleasepool {
        NSArray<NSScreen*>* screens = [NSScreen screens];
        if (screens.count == 0) return out;
        const CGFloat top = screens[0].frame.size.height;  // AppKit counts upwards from the primary's bottom edge
        auto box = [top](NSRect r) {
            return Box{(int)r.origin.x, (int)(top - r.origin.y - r.size.height), (int)r.size.width, (int)r.size.height};
        };
        for (NSScreen* s in screens) out.push_back({box(s.frame), box(s.visibleFrame), out.empty()});
    }
    std::sort(out.begin(), out.end(), [](const Monitor& a, const Monitor& b) {
        return a.bounds.x != b.bounds.x ? a.bounds.x < b.bounds.x : a.bounds.y < b.bounds.y;
    });
    return out;
}

// ---- events --------------------------------------------------------------------------------------------------------
void post(CGEventRef e) {
    if (!e) return;
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

void post_key(CGEventSourceRef src, CGKeyCode code, bool down, CGEventFlags flags) {
    CGEventRef ev = CGEventCreateKeyboardEvent(src, code, down);
    if (ev && flags) CGEventSetFlags(ev, flags);
    post(ev);
}

void mouse(CGEventType type, int x, int y, CGMouseButton b, int click_state) {
    CGEventRef e = CGEventCreateMouseEvent(nullptr, type, CGPointMake(x, y), b);
    if (e && click_state) CGEventSetIntegerValueField(e, kCGMouseEventClickState, click_state);
    post(e);
}

// ---- applications -----------------------------------------------------------------------------------------------
bool open_url(NSURL* url) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block BOOL ok = NO;
    [[NSWorkspace sharedWorkspace] openApplicationAtURL:url
                                          configuration:[NSWorkspaceOpenConfiguration configuration]
                                      completionHandler:^(NSRunningApplication* app, NSError* error) {
                                        ok = app != nil && error == nil;
                                        dispatch_semaphore_signal(done);
                                      }];
    dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * (int64_t)NSEC_PER_SEC));
    return ok;
}

// The application bundle whose name holds `name`, shortest first (like the Windows Start Menu search).
NSURL* find_application(const std::string& name) {
    const std::string q = to_lower(name);
    NSURL* best = nil;
    size_t best_len = SIZE_MAX;
    NSArray<NSString*>* roots = @[
        @"/Applications", @"/Applications/Utilities", @"/System/Applications", @"/System/Applications/Utilities",
        @"/System/Library/CoreServices", [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"]
    ];
    for (NSString* root in roots)
        for (NSString* item in [[NSFileManager defaultManager] contentsOfDirectoryAtPath:root error:nil]) {
            if (![item.pathExtension isEqualToString:@"app"]) continue;
            std::string stem = to_lower([item.stringByDeletingPathExtension UTF8String]);
            if (stem.find(q) == std::string::npos || stem.find("uninstall") != std::string::npos || stem.size() >= best_len)
                continue;
            best = [NSURL fileURLWithPath:[root stringByAppendingPathComponent:item]];
            best_len = stem.size();
        }
    return best;
}

class MacDesktop : public Desktop {
public:
    std::vector<Window> windows(std::string* err) override {
        std::vector<Window> out;
        if (!AXIsProcessTrusted()) {
            if (err) *err = kNoAccessibility;
            return out;
        }
        @autoreleasepool {
            // Applications front to back, from the window server's on-screen order.
            std::vector<int> order;
            if (CFArrayRef info = CGWindowListCopyWindowInfo(
                    kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID)) {
                for (NSDictionary* d in (NSArray*)info) {
                    int pid = [d[(NSString*)kCGWindowOwnerPID] intValue];
                    if ([d[(NSString*)kCGWindowLayer] intValue] == 0 && std::find(order.begin(), order.end(), pid) == order.end())
                        order.push_back(pid);
                }
                CFRelease(info);
            }
            for (NSRunningApplication* app in [[NSWorkspace sharedWorkspace] runningApplications]) {
                int pid = app.processIdentifier;
                if (app.activationPolicy == NSApplicationActivationPolicyRegular &&
                    std::find(order.begin(), order.end(), pid) == order.end())
                    order.push_back(pid);  // only minimized or hidden windows
            }
        }
        for (int pid : order) {
            if (pid == getpid()) continue;  // our own windows are never listed
            std::string process = process_name(pid);
            CF app = app_element(pid);
            for (auto& win : list(ax(app), kAXWindowsAttribute)) {
                Window w;
                if (describe_window(win, pid, process, &w)) {
                    w.maximized = is_maximized(w);
                    out.push_back(std::move(w));
                }
            }
        }
        return out;
    }

    bool front(Window* out) override {
        if (!AXIsProcessTrusted()) return false;
        CF system = own(AXUIElementCreateSystemWide());
        CF app = attr(ax(system), kAXFocusedApplicationAttribute);
        int pid = pid_of(ax(app));
        if (!pid) {
            @autoreleasepool {
                pid = [[[NSWorkspace sharedWorkspace] frontmostApplication] processIdentifier];
            }
            app = app_element(pid);
        }
        if (!pid) return false;
        if (pid == getpid()) {  // never inspected
            *out = {};
            out->id = ~0ull;
            out->pid = pid;
            out->own = true;
            return true;
        }
        AXUIElementSetMessagingTimeout(ax(app), 1.0f);
        CF win = attr(ax(app), kAXFocusedWindowAttribute);
        if (!win) win = attr(ax(app), kAXMainWindowAttribute);
        if (!win || !describe_window(win, pid, process_name(pid), out)) return false;
        out->maximized = is_maximized(*out);
        return true;
    }

    bool activate(const Window& w, std::string* err) override {
        CF win = window_of(w), app = app_element(w.pid);
        if (!win) return fail(err, "that window has gone");
        if (w.minimized) set_flag(ax(win), kAXMinimizedAttribute, false);
        set_flag(ax(win), kAXMainAttribute, true);
        AXUIElementPerformAction(ax(win), kAXRaiseAction);
        set_flag(ax(app), kAXFrontmostAttribute, true);
        @autoreleasepool {
            [[NSRunningApplication runningApplicationWithProcessIdentifier:w.pid]
                activateWithOptions:NSApplicationActivateIgnoringOtherApps];
        }
        for (int i = 0; i < 25; ++i) {
            Window now;
            if (front(&now) && now.pid == w.pid) return true;
            usleep(20000);
        }
        return fail(err, "macOS did not bring that window to the front");
    }

    bool minimize(const Window& w, std::string* err) override {
        CF win = window_of(w);
        return (win && set_flag(ax(win), kAXMinimizedAttribute, true)) || fail(err, "the window could not be minimized");
    }
    bool maximize(const Window& w, std::string* err) override {
        CF win = window_of(w);
        if (!win) return fail(err, "that window has gone");
        set_flag(ax(win), kAXMinimizedAttribute, false);
        Box now{};
        frame_of(ax(win), &now);
        Box work = work_for(now);
        if (!is_maximized(w)) remember(w.id, now);
        return set_frame(ax(win), work) || fail(err, "the window could not be resized");
    }
    bool restore(const Window& w, std::string* err) override {
        CF win = window_of(w);
        if (!win) return fail(err, "that window has gone");
        if (w.minimized) return set_flag(ax(win), kAXMinimizedAttribute, false) || fail(err, "the window could not be restored");
        Box before;
        if (recall(w.id, &before)) set_frame(ax(win), before);
        return activate(w, err);
    }
    bool close(const Window& w, std::string* err) override {
        CF win = window_of(w);
        CF button = win ? attr(ax(win), kAXCloseButtonAttribute) : CF();
        return (button && AXUIElementPerformAction(ax(button), kAXPressAction) == kAXErrorSuccess) ||
               fail(err, "that window has no close button");
    }
    bool place(const Window& w, const Box& frame, std::string* err) override {
        CF win = window_of(w);
        if (!win) return fail(err, "that window has gone");
        set_flag(ax(win), kAXMinimizedAttribute, false);
        Box now{};
        if (frame_of(ax(win), &now)) remember(w.id, now);
        return set_frame(ax(win), frame) || fail(err, "the window could not be moved (full screen?)");
    }
    std::vector<Monitor> monitors() override { return screen_list(); }

    bool launch(const std::string& name) override {
        @autoreleasepool {
            std::string alias = mac_app_alias(name);
            NSURL* url = find_application(alias.empty() ? name : alias);
            if (!url && !alias.empty()) url = find_application(name);
            return url && open_url(url);
        }
    }

    bool accessibility(std::string* err) override {
        if (AXIsProcessTrusted()) return true;
        *err = kNoAccessibility;
        return false;
    }

    std::vector<Element> elements(const Window& w) override {
        std::vector<Element> out;
        CF win = window_of(w);
        if (!win) return out;
        CF app = app_element(w.pid);
        // Chromium / Electron only build the tree when asked.
        set_flag(ax(app), CFSTR("AXManualAccessibility"), true);
        auto add = [&](const CF& el) {
            Element e = describe(el, w.process);
            if (e.role != "element") out.push_back(std::move(e));
            return out.size() < 600;
        };
        // The menu bar belongs to the application: its titles, and the items of a menu that is open.
        CF bar = attr(ax(app), kAXMenuBarAttribute);
        if (bar)
            for (auto& item : list(ax(bar), kAXChildrenAttribute)) {
                add(item);
                if (!flag(ax(item), kAXSelectedAttribute, false)) continue;
                int visited = 0;
                walk(item, nullptr, 0, &visited, [&](const CF& el) { return el.get() == item.get() || add(el); });
            }
        int visited = 0;
        walk(win, &w.frame, 0, &visited, add);
        return out;
    }

    std::string static_text(const Window& w, size_t max) override {
        std::string out;
        CF win = window_of(w);
        if (!win) return out;
        int visited = 0;
        walk(win, &w.frame, 0, &visited, [&](const CF& el) {
            std::string role = str(ax(el), kAXRoleAttribute);
            if (role == "AXStaticText" || role == "AXHeading") {
                std::string s = trim(str(ax(el), kAXValueAttribute));
                if (s.empty()) s = trim(str(ax(el), kAXTitleAttribute));
                if (!s.empty()) out += s + "\n";
            }
            return out.size() < max;
        });
        return out;
    }

    bool focused(Element* out) override {
        CF el = focused_element();
        const bool secure = IsSecureEventInputEnabled();  // a password is being typed somewhere
        if (!el) {
            *out = {};
            out->password = secure;
            return secure;
        }
        int pid = pid_of(ax(el));
        if (pid == getpid()) {
            *out = {};
            return true;
        }
        *out = describe(el, process_name(pid));
        out->password = out->password || secure;
        return true;
    }

    bool element_at(int x, int y, Element* out, Window* owner) override {
        CF system = own(AXUIElementCreateSystemWide());
        AXUIElementRef raw = nullptr;
        if (AXUIElementCopyElementAtPosition(ax(system), (float)x, (float)y, &raw) != kAXErrorSuccess || !raw) return false;
        CF el = own(raw);
        const int pid = pid_of(raw);
        if (pid == getpid()) {
            *owner = {};
            owner->id = ~0ull;
            owner->own = true;
            *out = {};
            return true;
        }
        const std::string process = process_name(pid);
        CF win = attr(raw, kAXWindowAttribute);
        if (str(raw, kAXRoleAttribute) == "AXWindow") win = el;
        if (!win || !describe_window(win, pid, process, owner)) {
            // Menus have no window of their own: they belong to the application's front one.
            if (!front(owner) || owner->pid != pid) return false;
        }
        // A click often lands on a label inside the control: walk up to something app_snapshot would list.
        *out = {};
        for (int depth = 0; el && depth < 5; ++depth) {
            Element e = describe(el, process);
            if (e.password || e.role != "element") {
                *out = std::move(e);
                break;
            }
            el = attr(ax(el), kAXParentAttribute);
        }
        return true;
    }

    std::string value(const Element& e) override {
        CF el = std::static_pointer_cast<const void>(e.native);
        if (!el || e.password || str(ax(el), kAXSubroleAttribute) == "AXSecureTextField") return {};
        std::string v = str(ax(el), kAXValueAttribute);
        return v.size() > 4000 ? v.substr(0, 4000) : v;
    }
    bool alive(const Element& e) override {
        CF el = std::static_pointer_cast<const void>(e.native);
        return el && attr(ax(el), kAXRoleAttribute) != nullptr;
    }
    bool press(const Element& e) override {
        CF el = std::static_pointer_cast<const void>(e.native);
        if (!el || e.role == "textbox" || e.role == "document" || e.role == "slider" || e.role == "spinner") return false;
        return AXUIElementPerformAction(ax(el), kAXPressAction) == kAXErrorSuccess;
    }
    bool focus_element(const Element& e) override {
        CF el = std::static_pointer_cast<const void>(e.native);
        return el && set_flag(ax(el), kAXFocusedAttribute, true);
    }

    bool owns_point(const Window& w, int x, int y) override {
        CF system = own(AXUIElementCreateSystemWide());
        AXUIElementRef raw = nullptr;
        if (AXUIElementCopyElementAtPosition(ax(system), (float)x, (float)y, &raw) != kAXErrorSuccess || !raw) return false;
        CF el = own(raw);
        return pid_of(raw) == w.pid;
    }

    bool click(int x, int y, MouseButton b, int count, std::string* err) override {
        if (!AXIsProcessTrusted()) return fail(err, kNoAccessibility);
        const bool right = b == MouseButton::Right;
        const CGMouseButton button = right ? kCGMouseButtonRight : kCGMouseButtonLeft;
        mouse(kCGEventMouseMoved, x, y, button, 0);
        usleep(40000);
        for (int i = 1; i <= count; ++i) {
            mouse(right ? kCGEventRightMouseDown : kCGEventLeftMouseDown, x, y, button, i);
            mouse(right ? kCGEventRightMouseUp : kCGEventLeftMouseUp, x, y, button, i);
            usleep(60000);
        }
        return true;
    }

    bool drag(int x0, int y0, int x1, int y1, const StillOk& still_ok, std::string* err) override {
        if (!AXIsProcessTrusted()) return fail(err, kNoAccessibility);
        mouse(kCGEventMouseMoved, x0, y0, kCGMouseButtonLeft, 0);
        usleep(60000);
        mouse(kCGEventLeftMouseDown, x0, y0, kCGMouseButtonLeft, 1);
        usleep(120000);
        bool aborted = false;
        for (int i = 1; i <= 20 && !aborted; ++i) {
            mouse(kCGEventLeftMouseDragged, x0 + (x1 - x0) * i / 20, y0 + (y1 - y0) * i / 20, kCGMouseButtonLeft, 1);
            usleep(15000);
            aborted = still_ok && !still_ok();
        }
        if (aborted) {  // Escape cancels the drag before the button is released
            post_key(nullptr, 53, true, 0);
            post_key(nullptr, 53, false, 0);
        }
        usleep(80000);
        mouse(kCGEventLeftMouseUp, x1, y1, kCGMouseButtonLeft, 1);
        if (aborted) err->clear();
        return !aborted;
    }

    std::string key(const Hotkey& h) override {
        uint32_t extra = 0;
        CGKeyCode code = 0;
        if (!h.key.empty()) {
            int k = mac_keycode_for(h.key, &extra);
            if (k < 0) return "unknown key '" + h.key + "'";
            code = (CGKeyCode)k;
        }
        if (!AXIsProcessTrusted()) return kNoAccessibility;
        static const std::map<std::string, std::pair<CGKeyCode, CGEventFlags>> mods = {
            {"ctrl", {59, kCGEventFlagMaskControl}}, {"shift", {56, kCGEventFlagMaskShift}},
            {"alt", {58, kCGEventFlagMaskAlternate}}, {"meta", {55, kCGEventFlagMaskCommand}},
        };
        CF src = own(CGEventSourceCreate(kCGEventSourceStateHIDSystemState));
        CGEventSourceRef s = (CGEventSourceRef)src.get();
        CGEventFlags all = (CGEventFlags)extra;
        for (auto& m : h.mods) all |= mods.at(m).second;
        for (auto& m : h.mods) post_key(s, mods.at(m).first, true, all);
        if (!h.key.empty()) {
            post_key(s, code, true, all);
            post_key(s, code, false, all);
        }
        for (auto it = h.mods.rbegin(); it != h.mods.rend(); ++it) post_key(s, mods.at(*it).first, false, 0);
        return "";
    }

    std::string type(const std::string& text, const StillOk& still_ok) override {
        if (!AXIsProcessTrusted()) return kNoAccessibility;
        CF src = own(CGEventSourceCreate(kCGEventSourceStateHIDSystemState));
        CGEventSourceRef s = (CGEventSourceRef)src.get();
        int sent = 0;
        for (wchar_t wc : widen(text)) {
            uint32_t cp = (uint32_t)wc;
            if (cp == '\r') continue;
            if (sent++ % 20 == 0 && still_ok && !still_ok()) return "stopped typing (cancelled or the focus moved).";
            if (cp == '\n' || cp == '\t') {
                post_key(s, cp == '\n' ? 36 : 48, true, 0);
                post_key(s, cp == '\n' ? 36 : 48, false, 0);
            } else {
                UniChar units[2];
                UniCharCount n = 1;
                if (cp >= 0x10000) {
                    cp -= 0x10000;
                    units[0] = (UniChar)(0xD800 + (cp >> 10));
                    units[1] = (UniChar)(0xDC00 + (cp & 0x3FF));
                    n = 2;
                } else {
                    units[0] = (UniChar)cp;
                }
                for (int down = 1; down >= 0; --down) {
                    CGEventRef ev = CGEventCreateKeyboardEvent(s, 0, down == 1);
                    if (ev) CGEventKeyboardSetUnicodeString(ev, n, units);
                    post(ev);
                }
            }
            usleep(sent % 20 ? 1000 : 15000);
        }
        return "";
    }

    std::string scroll(const ScrollSpec& spec) override {
        if (!AXIsProcessTrusted()) return kNoAccessibility;
        int32_t v = 0, h = 0;
        mac_scroll_values(spec, &v, &h);
        post(CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 2, v, h));
        return "";
    }

private:
    static bool fail(std::string* err, const char* why) {
        *err = why;
        return false;
    }
    static Box work_for(const Box& f) {
        auto ms = screen_list();
        const int cx = f.x + f.w / 2, cy = f.y + f.h / 2;
        for (auto& m : ms)
            if (cx >= m.bounds.x && cx < m.bounds.x + m.bounds.w && cy >= m.bounds.y && cy < m.bounds.y + m.bounds.h)
                return m.work;
        return ms.empty() ? f : ms[0].work;
    }
    static bool is_maximized(const Window& w) {
        if (w.minimized) return false;
        Box work = work_for(w.frame);
        return std::abs(w.frame.x - work.x) <= 4 && std::abs(w.frame.y - work.y) <= 4 && std::abs(w.frame.w - work.w) <= 8 &&
               std::abs(w.frame.h - work.h) <= 8;
    }
    // Where a window was before we resized it, for window_action restore.
    void remember(std::uint64_t id, const Box& b) {
        std::lock_guard<std::mutex> lk(mu_);
        if (before_.size() > 100) before_.clear();
        before_[id] = b;
    }
    bool recall(std::uint64_t id, Box* b) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = before_.find(id);
        if (it == before_.end()) return false;
        *b = it->second;
        before_.erase(it);
        return true;
    }
    std::mutex mu_;
    std::map<std::uint64_t, Box> before_;
};

// ---- watching input ------------------------------------------------------------------------------------------------
std::string name_of_keycode(int code) {
    static const std::map<int, std::string> names = [] {
        std::map<int, std::string> m;
        std::vector<std::string> all = {"enter", "tab",  "space", "backspace", "escape", "delete", "home", "end",
                                        "pageup", "pagedown", "left", "right", "up",   "down"};
        for (char c : std::string("abcdefghijklmnopqrstuvwxyz0123456789-=[];'\\,./`")) all.push_back(std::string(1, c));
        for (int i = 1; i <= 20; ++i) all.push_back("f" + std::to_string(i));
        for (auto& n : all)
            if (int k = mac_keycode_for(n, nullptr); k >= 0) m.emplace(k, n);
        m[76] = "enter";  // keypad Enter
        return m;
    }();
    auto it = names.find(code);
    return it == names.end() ? std::string() : it->second;
}

struct Tap {
    std::function<void(const InputEvent&)> sink;
    CFMachPortRef port = nullptr;
    CFRunLoopRef loop = nullptr;
};

CGEventRef tap_callback(CGEventTapProxy, CGEventType type, CGEventRef ev, void* user) {
    auto* tap = static_cast<Tap*>(user);
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(tap->port, true);
        return ev;
    }
    // Events posted by a program (including the assistant's own) are not the user doing something.
    if (CGEventGetIntegerValueField(ev, kCGEventSourceUnixProcessID) != 0) return ev;
    InputEvent out{};
    out.time_ms = (std::uint64_t)(CGEventGetTimestamp(ev) / 1000000);
    if (type == kCGEventLeftMouseDown || type == kCGEventRightMouseDown) {
        CGPoint p = CGEventGetLocation(ev);
        out.kind = InputEvent::Click;
        out.x = (int)p.x;
        out.y = (int)p.y;
        out.right = type == kCGEventRightMouseDown;
        tap->sink(out);
        return ev;
    }
    const int code = (int)CGEventGetIntegerValueField(ev, kCGKeyboardEventKeycode);
    const CGEventFlags f = CGEventGetFlags(ev);
    const std::string name = name_of_keycode(code);
    // Unnamed keys in the main block and the number pad type characters too.
    const bool text = name.size() == 1 || name == "space" || name == "backspace" || name == "delete" ||
                      (name.empty() && code < 96);
    const bool option = (f & kCGEventFlagMaskAlternate) != 0;
    if (classify_key(name == "=" ? "plus" : name == "-" ? "minus" : name, text, type == kCGEventKeyDown,
                     (f & kCGEventFlagMaskControl) != 0, option && !text,  // Option+letter types a character
                     (f & kCGEventFlagMaskShift) != 0, (f & kCGEventFlagMaskCommand) != 0, "cmd", &out))
        tap->sink(out);
    return ev;
}

}  // namespace

std::unique_ptr<Desktop> make_platform_desktop() { return std::make_unique<MacDesktop>(); }

std::function<void()> observe_input(std::function<void(const InputEvent&)> sink, std::string* err) {
    auto tap = std::make_shared<Tap>();
    tap->sink = std::move(sink);
    auto ready = std::make_shared<std::promise<bool>>();
    auto stop = std::make_shared<std::atomic<bool>>(false);
    auto result = ready->get_future();
    auto thread = std::make_shared<std::thread>([tap, ready, stop] {
        const CGEventMask mask = CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventRightMouseDown) |
                                 CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp);
        tap->port = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionListenOnly, mask,
                                     tap_callback, tap.get());
        if (!tap->port) {
            ready->set_value(false);
            return;
        }
        CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(nullptr, tap->port, 0);
        tap->loop = CFRunLoopGetCurrent();
        CFRunLoopAddSource(tap->loop, source, kCFRunLoopCommonModes);
        CGEventTapEnable(tap->port, true);
        ready->set_value(true);
        while (!*stop) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
        CGEventTapEnable(tap->port, false);
        CFRunLoopRemoveSource(tap->loop, source, kCFRunLoopCommonModes);
        CFRelease(source);
        CFRelease(tap->port);
    });
    if (!result.get()) {
        thread->join();
        *err = "watching needs the Input Monitoring permission (System Settings > Privacy & Security > Input Monitoring).";
        return {};
    }
    return [thread, stop] {
        *stop = true;
        if (thread->joinable()) thread->join();
    };
}

}  // namespace vc::desk
