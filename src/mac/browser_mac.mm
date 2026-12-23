// macOS browser tools (A12 browser-unix): Accessibility API (AXUIElement) on the user's real Safari / Chrome / Edge /
// Firefox / Brave / Arc / Opera / Vivaldi window, no extension or debug port. Shared logic (cache resolution,
// formatting, URL validation, safety rules) lives in src/posix/browser_common.cpp and mirrors src/tools/browser.cpp.
#include <ApplicationServices/ApplicationServices.h>
#include <AppKit/AppKit.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "mac/permissions_mac.h"
#include "posix/browser_common.h"
#include "posix/desktop.h"
#include "tools/builtin.h"
#include "util.h"

namespace vc::tools::browser {
namespace {

// ---- AXUIElement reference wrapper -------------------------------------------------------------------------------
struct AxRef {
    AXUIElementRef p = nullptr;
    AxRef() = default;
    AxRef(AXUIElementRef r, bool retain) : p(r) {
        if (p && retain) CFRetain(p);
    }
    explicit AxRef(AXUIElementRef owned) : p(owned) {}
    AxRef(const AxRef& o) : p(o.p) {
        if (p) CFRetain(p);
    }
    AxRef(AxRef&& o) noexcept : p(o.p) { o.p = nullptr; }
    AxRef& operator=(const AxRef& o) {
        if (this != &o) {
            if (p) CFRelease(p);
            p = o.p;
            if (p) CFRetain(p);
        }
        return *this;
    }
    AxRef& operator=(AxRef&& o) noexcept {
        if (this != &o) {
            if (p) CFRelease(p);
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    ~AxRef() {
        if (p) CFRelease(p);
    }
    explicit operator bool() const { return p != nullptr; }
};

SnapshotCache<AxRef>& cache() {
    static SnapshotCache<AxRef> c;
    return c;
}

// ---- CoreFoundation / AX attribute helpers -----------------------------------------------------------------------
std::string cf_to_utf8(CFStringRef s) {
    if (!s) return {};
    CFIndex len = CFStringGetLength(s);
    CFIndex maxsz = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
    if (maxsz <= 0) return {};
    std::string buf((size_t)maxsz, '\0');
    if (!CFStringGetCString(s, buf.data(), maxsz, kCFStringEncodingUTF8)) return {};
    buf.resize(std::strlen(buf.c_str()));
    return buf;
}

std::string ax_string_attr(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return {};
    std::string out;
    if (CFGetTypeID(v) == CFStringGetTypeID()) out = cf_to_utf8((CFStringRef)v);
    CFRelease(v);
    return out;
}

bool ax_num_attr(AXUIElementRef el, CFStringRef attr, double* out) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) ok = CFNumberGetValue((CFNumberRef)v, kCFNumberDoubleType, out);
    CFRelease(v);
    return ok;
}

bool ax_bool_attr(AXUIElementRef el, CFStringRef attr, bool* out) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        *out = CFBooleanGetValue((CFBooleanRef)v) != false;
        ok = true;
    }
    CFRelease(v);
    return ok;
}

bool ax_element_attr(AXUIElementRef el, CFStringRef attr, AxRef* out) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == AXUIElementGetTypeID()) {
        *out = AxRef((AXUIElementRef)v);  // takes ownership
        ok = true;
    } else {
        CFRelease(v);
    }
    return ok;
}

std::vector<AxRef> ax_children(AXUIElementRef el) {
    std::vector<AxRef> out;
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, kAXChildrenAttribute, &v) != kAXErrorSuccess || !v) return out;
    if (CFGetTypeID(v) == CFArrayGetTypeID()) {
        CFArrayRef arr = (CFArrayRef)v;
        CFIndex n = CFArrayGetCount(arr);
        out.reserve((size_t)std::min<CFIndex>(n, 256));
        for (CFIndex i = 0; i < n; ++i) {
            CFTypeRef c = CFArrayGetValueAtIndex(arr, i);
            if (c && CFGetTypeID(c) == AXUIElementGetTypeID()) out.emplace_back((AXUIElementRef)c, true);
        }
    }
    CFRelease(v);
    return out;
}

bool ax_first_window(AXUIElementRef app, AxRef* out) {
    CFTypeRef v = nullptr;
    if (!app || AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == CFArrayGetTypeID()) {
        CFArrayRef arr = (CFArrayRef)v;
        for (CFIndex i = 0; i < CFArrayGetCount(arr) && !ok; ++i) {
            CFTypeRef c = CFArrayGetValueAtIndex(arr, i);
            if (c && CFGetTypeID(c) == AXUIElementGetTypeID()) {
                *out = AxRef((AXUIElementRef)c, true);
                ok = true;
            }
        }
    }
    CFRelease(v);
    return ok;
}

bool ax_point_attr(AXUIElementRef el, CFStringRef attr, CGPoint* pt) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == AXValueGetTypeID()) ok = AXValueGetValue((AXValueRef)v, (AXValueType)kAXValueCGPointType, (void*)pt);
    CFRelease(v);
    return ok;
}

bool ax_size_attr(AXUIElementRef el, CFStringRef attr, CGSize* sz) {
    CFTypeRef v = nullptr;
    if (!el || AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return false;
    bool ok = false;
    if (CFGetTypeID(v) == AXValueGetTypeID()) ok = AXValueGetValue((AXValueRef)v, (AXValueType)kAXValueCGSizeType, (void*)sz);
    CFRelease(v);
    return ok;
}

// Element still exists in the app's accessibility tree.
bool ax_alive(AXUIElementRef el) {
    if (!el) return false;
    CFTypeRef v = nullptr;
    AXError e = AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &v);
    if (v) CFRelease(v);
    return e == kAXErrorSuccess;
}

// ---- browser app / window lookup ---------------------------------------------------------------------------------
bool is_browser_running_app(NSRunningApplication* app) {
    if (!app || app.activationPolicy != NSApplicationActivationPolicyRegular) return false;
    NSString* bid = app.bundleIdentifier;
    NSString* name = app.localizedName;
    if (bid && is_browser_bundle_id([bid UTF8String])) return true;
    if (name && is_browser_app_name([name UTF8String])) return true;
    return false;
}

// Frontmost app if it is a browser; otherwise activate the first running browser (like the Windows topmost-window
// fallback) and use that.
bool find_running_browser(pid_t* pid_out) {
    pid_t pid = 0;
    @autoreleasepool {
        NSWorkspace* ws = [NSWorkspace sharedWorkspace];
        NSRunningApplication* front = ws.frontmostApplication;
        if (is_browser_running_app(front)) {
            pid = front.processIdentifier;
        } else {
            for (NSRunningApplication* app in ws.runningApplications) {
                if (!is_browser_running_app(app)) continue;
                [app activateWithOptions:NSApplicationActivateAllWindows];
                usleep(250 * 1000);
                pid = app.processIdentifier;
                break;
            }
        }
    }
    *pid_out = pid;
    return pid != 0;
}

// Browser process in front (0 when a non-browser app is frontmost) for the "different browser window" guard.
pid_t frontmost_browser_pid() {
    pid_t pid = 0;
    @autoreleasepool {
        NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (is_browser_running_app(front)) pid = front.processIdentifier;
    }
    return pid;
}

void bring_pid_front(pid_t pid) {
    if (pid <= 0) return;
    @autoreleasepool {
        for (NSRunningApplication* app in [[NSWorkspace sharedWorkspace] runningApplications]) {
            if (app.processIdentifier == pid) {
                [app activateWithOptions:NSApplicationActivateAllWindows];
                break;
            }
        }
    }
}

std::string accessibility_error() {
    if (vc::platform::mac::check_permissions().accessibility) return {};
    return "Accessibility permission is required for browser control. Open System Settings > Privacy & Security > "
           "Accessibility: enable VoiceController, then restart the app.";
}

struct BrowserWindow {
    pid_t pid = 0;
    std::string token;  // browser process id (stable across calls for the same app window)
    AxRef app, window;
};

bool find_browser_window(BrowserWindow* out, std::string* err) {
    std::string perm = accessibility_error();
    if (!perm.empty()) {
        *err = perm;
        return false;
    }
    pid_t pid = 0;
    if (!find_running_browser(&pid)) {
        *err = kErrNoBrowser;
        return false;
    }
    out->pid = pid;
    out->token = std::to_string((int)pid);
    out->app = AxRef(AXUIElementCreateApplication(pid));
    if (!out->app) {
        *err = "cannot read the browser window.";
        return false;
    }
    // Chromium-based browsers only expose web content when this is set on the application element.
    AXUIElementSetAttributeValue(out->app.p, CFSTR("AXEnhancedUserInterface"), kCFBooleanTrue);
    AXUIElementSetAttributeValue(out->app.p, CFSTR("AXManualAccessibility"), kCFBooleanTrue);
    AxRef win;
    if (!ax_element_attr(out->app.p, kAXFocusedWindowAttribute, &win) && !ax_first_window(out->app.p, &win)) {
        *err = "cannot read the browser window.";
        return false;
    }
    out->window = win;
    return true;
}

bool find_role_recursive(AXUIElementRef el, const std::string& want, AxRef* out, int depth, int* visited) {
    if (!el || depth > 40 || *visited > 4000) return false;
    ++*visited;
    if (ax_string_attr(el, kAXRoleAttribute) == want) {
        *out = AxRef(el, true);
        return true;
    }
    for (auto& c : ax_children(el))
        if (find_role_recursive(c.p, want, out, depth + 1, visited)) return true;
    return false;
}

// ---- address bar -------------------------------------------------------------------------------------------------
std::string address_bar_url_rec(AXUIElementRef el, int depth, int* visited, int* checked) {
    if (!el || depth > 30 || *visited > 3000 || *checked >= 40) return {};
    ++*visited;
    std::string role = ax_string_attr(el, kAXRoleAttribute);
    if (role == "AXTextField" || role == "AXComboBox") {
        if (*checked >= 40) return {};
        ++*checked;
        std::string names = ax_string_attr(el, kAXDescriptionAttribute) + " " + ax_string_attr(el, kAXTitleAttribute) +
                            " " + ax_string_attr(el, kAXIdentifierAttribute) + " " +
                            ax_string_attr(el, kAXHelpAttribute) + " " + ax_string_attr(el, kAXRoleDescriptionAttribute) +
                            " " + ax_string_attr(el, CFSTR("AXPlaceholderValue"));
        if (is_address_field_name(names)) {
            std::string v = ax_string_attr(el, kAXValueAttribute);
            if (!v.empty()) return v;
        }
    }
    for (auto& c : ax_children(el)) {
        std::string r = address_bar_url_rec(c.p, depth + 1, visited, checked);
        if (!r.empty()) return r;
    }
    return {};
}

std::string address_bar_url(AXUIElementRef window) {
    int visited = 0, checked = 0;
    return address_bar_url_rec(window, 0, &visited, &checked);
}

// ---- interactive element collection ------------------------------------------------------------------------------
struct Collector {
    CGRect win_rect{};
    bool have_win_rect = false;
    size_t max = 60;
    bool include_tabs = false;
    std::vector<AxRef> refs;
    std::vector<ElementInfo> info;
    std::vector<std::string> seen;
    int visited = 0;
};

bool rect_inside_window(const Collector& col, int x, int y, int w, int h) {
    if (!col.have_win_rect) return true;
    double ex2 = (double)x + w, ey2 = (double)y + h;
    return !(ex2 <= col.win_rect.origin.x || x >= col.win_rect.origin.x + col.win_rect.size.width ||
             ey2 <= col.win_rect.origin.y || y >= col.win_rect.origin.y + col.win_rect.size.height);
}

std::string mac_element_name(AXUIElementRef el, const std::string& role) {
    std::string name;
    const bool secure = ax_string_attr(el, kAXSubroleAttribute) == "AXSecureTextField";
    if (role == "textbox") {
        name = ax_string_attr(el, kAXDescriptionAttribute);
        if (name.empty()) name = ax_string_attr(el, kAXTitleAttribute);
        if (name.empty()) name = ax_string_attr(el, CFSTR("AXPlaceholderValue"));
        if (name.empty() && !secure) name = ax_string_attr(el, kAXValueAttribute);
    } else {
        name = ax_string_attr(el, kAXTitleAttribute);
        if (name.empty()) name = ax_string_attr(el, kAXDescriptionAttribute);
        if (name.empty()) name = ax_string_attr(el, kAXValueAttribute);
    }
    return name;
}

void collect_mac(Collector& col, AXUIElementRef el, int depth) {
    if (!el || depth > 40 || col.visited > 4000 || col.info.size() >= col.max) return;
    ++col.visited;
    std::string ax_role = ax_string_attr(el, kAXRoleAttribute);
    const char* mapped = mac_role_for(ax_role);
    if (mapped && *mapped && (col.include_tabs || std::string(mapped) != "tab")) {
        bool has_ext = false;
        int x = 0, y = 0, w = 0, h = 0;
        CGPoint pt{};
        CGSize sz{};
        if (ax_point_attr(el, kAXPositionAttribute, &pt) && ax_size_attr(el, kAXSizeAttribute, &sz)) {
            has_ext = true;
            x = (int)pt.x;
            y = (int)pt.y;
            w = (int)(sz.width + 0.5);
            h = (int)(sz.height + 0.5);
        }
        // Offscreen (entirely outside the window) elements are skipped even when they have a real size.
        if (has_ext && !rect_inside_window(col, x, y, w, h)) return;
        ElementInfo info;
        std::string name = mac_element_name(el, mapped);
        const bool secure = ax_string_attr(el, kAXSubroleAttribute) == "AXSecureTextField";
        if (accept_element(col.seen, mapped, name, x, y, w, h, has_ext, secure, &info)) {
            col.refs.emplace_back(el, true);
            col.info.push_back(info);
            if (col.info.size() >= col.max) return;
        }
    }
    for (auto& c : ax_children(el)) {
        collect_mac(col, c.p, depth + 1);
        if (col.info.size() >= col.max) return;
    }
}

// A tab is an AXTab, or an AXRadioButton inside an AXTabGroup (Safari / Chromium tab strips).
struct TabCollector {
    std::vector<AxRef> refs;
    std::vector<TabInfo> tabs;
    int visited = 0;
};

void collect_tabs_mac(TabCollector& tc, AXUIElementRef el, bool in_tab_group, int depth) {
    if (!el || depth > 40 || tc.visited > 4000 || tc.tabs.size() >= 40) return;
    ++tc.visited;
    std::string role = ax_string_attr(el, kAXRoleAttribute);
    if (role == "AXTab" || (in_tab_group && role == "AXRadioButton")) {
        std::string name = ax_string_attr(el, kAXTitleAttribute);
        if (name.empty()) name = ax_string_attr(el, kAXDescriptionAttribute);
        name = trim(name);
        if (!name.empty()) {
            bool selected = false;
            double val = 0;
            if (ax_num_attr(el, kAXValueAttribute, &val)) {
                selected = val != 0;
            } else {
                bool sel = false;
                if (ax_bool_attr(el, CFSTR("AXSelected"), &sel)) selected = sel;
            }
            tc.refs.emplace_back(el, true);
            tc.tabs.push_back({name, selected});
            if (tc.tabs.size() >= 40) return;
        }
    }
    bool child_in_group = in_tab_group || role == "AXTabGroup";
    for (auto& c : ax_children(el)) {
        collect_tabs_mac(tc, c.p, child_in_group, depth + 1);
        if (tc.tabs.size() >= 40) return;
    }
}

// ---- page text ---------------------------------------------------------------------------------------------------
void collect_page_text(AXUIElementRef el, int depth, int* visited, const Collector& view, std::string& out,
                       size_t max) {
    if (!el || depth > 40 || *visited > 5000 || out.size() >= max) return;
    ++*visited;
    std::string role = ax_string_attr(el, kAXRoleAttribute);
    if (role == "AXStaticText" || role == "AXHeading") {
        bool visible = true;
        CGPoint pt{};
        CGSize sz{};
        if (ax_point_attr(el, kAXPositionAttribute, &pt) && ax_size_attr(el, kAXSizeAttribute, &sz)) {
            visible = sz.width >= 1 && sz.height >= 1 &&
                      rect_inside_window(view, (int)pt.x, (int)pt.y, (int)(sz.width + 0.5), (int)(sz.height + 0.5));
        }
        if (visible) {
            std::string v = ax_string_attr(el, kAXValueAttribute);
            if (v.empty()) v = ax_string_attr(el, kAXTitleAttribute);
            v = trim(v);
            if (!v.empty()) {
                out += v;
                out += "\n";
                if (out.size() >= max) return;
            }
        }
    }
    for (auto& c : ax_children(el)) {
        collect_page_text(c.p, depth + 1, visited, view, out, max);
        if (out.size() >= max) return;
    }
}

// ---- input injection (CGEvent) -----------------------------------------------------------------------------------
constexpr CGKeyCode kKeyA = 0x00;
constexpr CGKeyCode kKeyW = 0x0D;
constexpr CGKeyCode kKeyT = 0x11;
constexpr CGKeyCode kKeyReturn = 0x24;
constexpr CGKeyCode kKeyL = 0x25;

void post_key(CGKeyCode code, bool down, CGEventFlags flags) {
    CGEventRef e = CGEventCreateKeyboardEvent(nullptr, code, down);
    if (!e) return;
    if (flags) CGEventSetFlags(e, flags);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

void post_combo(CGKeyCode key, CGEventFlags flags) {
    post_key(key, true, flags);
    usleep(20 * 1000);
    post_key(key, false, flags);
}

void press_key_action(KeyAction a) {
    switch (a) {
        case KeyAction::SelectAll: post_combo(kKeyA, kCGEventFlagMaskCommand); break;
        case KeyAction::AddressBar: post_combo(kKeyL, kCGEventFlagMaskCommand); break;
        case KeyAction::NewTab: post_combo(kKeyT, kCGEventFlagMaskCommand); break;
        case KeyAction::CloseTab: post_combo(kKeyW, kCGEventFlagMaskCommand); break;
        case KeyAction::Enter:
            post_key(kKeyReturn, true, 0);
            post_key(kKeyReturn, false, 0);
            break;
    }
}

std::vector<UniChar> utf8_to_utf16(const std::string& s) {
    std::vector<UniChar> out;
    std::wstring w = widen(s);  // UTF-32 on macOS
    for (wchar_t wc : w) {
        unsigned cp = (unsigned)wc;
        if (cp <= 0xFFFF) {
            out.push_back((UniChar)cp);
        } else {
            cp -= 0x10000;
            out.push_back((UniChar)(0xD800 + (cp >> 10)));
            out.push_back((UniChar)(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

void send_text_mac(const std::string& text) {
    std::vector<UniChar> units = utf8_to_utf16(text);
    std::vector<UniChar> chunk;
    auto flush = [&]() {
        if (chunk.empty()) return;
        CGEventRef down = CGEventCreateKeyboardEvent(nullptr, 0, true);
        if (down) {
            CGEventKeyboardSetUnicodeString(down, (UniCharCount)chunk.size(), chunk.data());
            CGEventPost(kCGHIDEventTap, down);
            CFRelease(down);
        }
        CGEventRef up = CGEventCreateKeyboardEvent(nullptr, 0, false);
        if (up) {
            CGEventKeyboardSetUnicodeString(up, (UniCharCount)chunk.size(), chunk.data());
            CGEventPost(kCGHIDEventTap, up);
            CFRelease(up);
        }
        chunk.clear();
        usleep(8 * 1000);
    };
    for (UniChar u : units) {
        if (u == '\r') continue;  // same as Windows send_text
        if (u == '\n') {
            flush();
            post_key(kKeyReturn, true, 0);
            post_key(kKeyReturn, false, 0);
            usleep(15 * 1000);
            continue;
        }
        chunk.push_back(u);
        if (chunk.size() >= 16) flush();
    }
    flush();
}

void mouse_click_at(int x, int y) {
    CGPoint pt = CGPointMake((CGFloat)x, (CGFloat)y);
    CGEventRef move = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
    if (move) {
        CGEventPost(kCGHIDEventTap, move);
        CFRelease(move);
    }
    usleep(40 * 1000);
    CGEventRef down = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseDown, pt, kCGMouseButtonLeft);
    if (down) {
        CGEventPost(kCGHIDEventTap, down);
        CFRelease(down);
    }
    CGEventRef up = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseUp, pt, kCGMouseButtonLeft);
    if (up) {
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(up);
    }
}

// Activates an element: AXPress first (works even when the element is partly covered), real mouse click as fallback
// (needed for text boxes, which do not support AXPress).
bool activate_mac(const AxRef& el, pid_t pid) {
    if (!el) return false;
    if (AXUIElementPerformAction(el.p, kAXPressAction) == kAXErrorSuccess) return true;
    CGPoint pt{};
    CGSize sz{};
    if (!ax_point_attr(el.p, kAXPositionAttribute, &pt) || !ax_size_attr(el.p, kAXSizeAttribute, &sz)) return false;
    if (sz.width < 2 || sz.height < 2) return false;
    bring_pid_front(pid);
    usleep(80 * 1000);
    mouse_click_at((int)(pt.x + sz.width / 2.0), (int)(pt.y + sz.height / 2.0));
    return true;
}

bool focus_field_mac(const AxRef& el, pid_t pid, int x, int y, int w, int h, bool has_ext) {
    if (el && AXUIElementSetAttributeValue(el.p, kAXFocusedAttribute, kCFBooleanTrue) == kAXErrorSuccess) return true;
    if (has_ext && w >= 2 && h >= 2) {
        bring_pid_front(pid);
        usleep(80 * 1000);
        mouse_click_at(x + w / 2, y + h / 2);
        return true;
    }
    return false;
}

// ---- shared helpers ----------------------------------------------------------------------------------------------
void ensure_snapshot_for_text(const json& a) {
    if (!wants_auto_snapshot(a)) return;
    if (!cache().empty()) return;
    browser_snapshot_impl(json::object());
}

}  // namespace

// ---- tools -------------------------------------------------------------------------------------------------------

std::string browser_snapshot_impl(const json& a) {
    std::string err;
    BrowserWindow win;
    if (!find_browser_window(&win, &err)) return "Error: " + err;

    bool whole = arg_string(a, {"scope"}, "page") == "browser";
    size_t max = (size_t)arg_int_clamped(a, "max", 60, 5, 150);

    Collector col;
    col.max = max;
    col.include_tabs = whole;
    CGPoint wp{};
    CGSize ws{};
    if (ax_point_attr(win.window.p, kAXPositionAttribute, &wp) && ax_size_attr(win.window.p, kAXSizeAttribute, &ws)) {
        col.win_rect = CGRectMake(wp.x, wp.y, ws.width, ws.height);
        col.have_win_rect = true;
    }

    bool page_scoped = false;
    for (int attempt = 0; attempt < 4 && col.info.empty(); ++attempt) {
        if (attempt) {
            // Chromium builds its accessibility tree lazily on the first request: wait and nudge it again.
            usleep(700 * 1000);
            AXUIElementSetAttributeValue(win.app.p, CFSTR("AXEnhancedUserInterface"), kCFBooleanTrue);
            AXUIElementSetAttributeValue(win.app.p, CFSTR("AXManualAccessibility"), kCFBooleanTrue);
        }
        AxRef root = win.window;
        if (!whole) {
            AxRef doc;
            int visited = 0;
            bool found = find_role_recursive(win.window.p, "AXWebArea", &doc, 0, &visited);
            if (!found && attempt < 3) continue;  // keep waiting for the page document
            if (found) {
                root = doc;
                page_scoped = true;
            }
        }
        col.refs.clear();
        col.info.clear();
        col.seen.clear();
        col.visited = 0;
        collect_mac(col, root.p, 0);
    }
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        cache().window_token = win.token;
        cache().refs = col.refs;
        cache().info = col.info;
    }
    std::string title = ax_string_attr(win.window.p, kAXTitleAttribute);
    std::string url = address_bar_url(win.window.p);
    return format_snapshot(title, url, col.info, whole, page_scoped);
}

std::string browser_click_impl(const json& a) {
    ensure_snapshot_for_text(a);
    AxRef el;
    std::string role, name, note, token;
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        ResolveResult rr = resolve_element(cache().info, a);
        if (!rr.ok) return "Error: " + rr.error;
        pid_t fg = frontmost_browser_pid();
        std::string guard =
            window_guard_error(cache().window_token, fg ? std::to_string((int)fg) : std::string());
        if (!guard.empty()) return "Error: " + guard;
        el = cache().refs[rr.index];
        role = cache().info[rr.index].role;
        name = cache().info[rr.index].name;
        note = rr.note;
        token = cache().window_token;
        if (!ax_alive(el.p)) return "Error: " + std::string(kErrElementGone);
    }
    pid_t pid = (pid_t)std::atoi(token.c_str());
    if (!activate_mac(el, pid)) return "Error: could not click " + element_label(role, name);
    usleep(450 * 1000);
    return click_result(role, name, note);
}

std::string browser_type_impl(const json& a) {
    TypeArgs t = parse_type_args(a);
    if (!t.error.empty()) return "Error: " + t.error;
    std::string what = "the focused field";
    AxRef el;
    pid_t pid = 0;
    int x = 0, y = 0, w = 0, h = 0;
    bool has_ext = false;
    if (t.has_target) {
        ensure_snapshot_for_text(a);
        std::string role, name, note, token;
        {
            std::lock_guard<std::mutex> lk(cache().mu);
            ResolveResult rr = resolve_element(cache().info, a);
            if (!rr.ok) return "Error: " + rr.error;
            pid_t fg = frontmost_browser_pid();
            std::string guard =
                window_guard_error(cache().window_token, fg ? std::to_string((int)fg) : std::string());
            if (!guard.empty()) return "Error: " + guard;
            el = cache().refs[rr.index];
            role = cache().info[rr.index].role;
            name = cache().info[rr.index].name;
            note = rr.note;
            bool pw = cache().info[rr.index].password;
            if (pw) return "Error: " + std::string(kErrPassword);
            if (!ax_alive(el.p)) return "Error: " + std::string(kErrElementGone);
            x = cache().info[rr.index].x;
            y = cache().info[rr.index].y;
            w = cache().info[rr.index].w;
            h = cache().info[rr.index].h;
            has_ext = w > 0 || h > 0;
            token = cache().window_token;
            what = element_label(role, name) + note;
        }
        pid = (pid_t)std::atoi(token.c_str());
        focus_field_mac(el, pid, x, y, w, h, has_ext);
        usleep(120 * 1000);
    }
    // Whatever has the focus receives the keys, with or without a named target.
    desk::Element focused;
    if (desk::desktop().focused(&focused) && focused.password) return "Error: " + std::string(kErrPassword);
    if (t.clear) {
        press_key_action(KeyAction::SelectAll);
        usleep(40 * 1000);
    }
    send_text_mac(t.text);
    if (t.submit) {
        usleep(80 * 1000);
        press_key_action(KeyAction::Enter);
        usleep(500 * 1000);
    }
    return type_result(t.text.size(), what, t.submit);
}

std::string browser_navigate_impl(const json& a) {
    std::string err;
    std::string url = normalize_navigate_url(arg_string(a, {"url"}, ""), &err);
    if (url.empty()) return "Error: " + err;
    BrowserWindow win;
    if (!find_browser_window(&win, &err)) return "Error: " + err;
    bring_pid_front(win.pid);
    usleep(150 * 1000);
    press_key_action(KeyAction::AddressBar);
    usleep(150 * 1000);
    press_key_action(KeyAction::SelectAll);
    send_text_mac(url);
    usleep(80 * 1000);
    press_key_action(KeyAction::Enter);
    usleep(1500 * 1000);
    cache().clear();  // the old page's elements are no longer valid
    return navigate_result(url);
}

std::string browser_get_text_impl(const json& a) {
    std::string err;
    BrowserWindow win;
    if (!find_browser_window(&win, &err)) return "Error: " + err;
    int max_chars = arg_int_clamped(a, "max_chars", 3000, 200, 10000);
    AxRef doc;
    int visited = 0;
    if (!find_role_recursive(win.window.p, "AXWebArea", &doc, 0, &visited))
        return "Error: no page content found.";

    Collector view;
    CGPoint wp{};
    CGSize ws{};
    if (ax_point_attr(win.window.p, kAXPositionAttribute, &wp) && ax_size_attr(win.window.p, kAXSizeAttribute, &ws)) {
        view.win_rect = CGRectMake(wp.x, wp.y, ws.width, ws.height);
        view.have_win_rect = true;
    }
    std::string text;
    int tvisited = 0;
    collect_page_text(doc.p, 0, &tvisited, view, text, (size_t)max_chars);
    text = trim(text);
    if (text.empty()) return "The page has no readable text yet (it may still be loading).";
    return clip_text(text, (size_t)max_chars);
}

std::string browser_tabs_impl(const json& a) {
    std::string action = arg_string(a, {"action"}, "list");
    std::string err;
    BrowserWindow win;
    if (!find_browser_window(&win, &err)) return "Error: " + err;
    if (action == "new") {
        bring_pid_front(win.pid);
        usleep(40 * 1000);
        press_key_action(KeyAction::NewTab);
        usleep(400 * 1000);
        return "Opened a new tab.";
    }
    if (action == "close") {
        bring_pid_front(win.pid);
        usleep(40 * 1000);
        press_key_action(KeyAction::CloseTab);
        usleep(300 * 1000);
        return "Closed the current tab.";
    }

    TabCollector tc;
    collect_tabs_mac(tc, win.window.p, false, 0);
    if (tc.tabs.empty()) return "No tabs found.";
    std::string out = format_tab_lines(tc.tabs);
    if (action == "list") return "Tabs:\n" + out;
    if (action == "switch") {
        int pick = pick_tab(tc.tabs, a);
        if (pick < 0 || pick >= (int)tc.tabs.size()) return "Error: no matching tab. Tabs:\n" + out;
        if (!activate_mac(tc.refs[pick], win.pid)) return "Error: could not switch to that tab.";
        usleep(300 * 1000);
        cache().clear();
        return "Switched to tab \"" + clip_text(tc.tabs[pick].name, 80) + "\".";
    }
    return "Error: unknown action '" + action + "'.";
}

}  // namespace vc::tools::browser
