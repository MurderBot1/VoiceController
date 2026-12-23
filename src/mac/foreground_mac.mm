// CoreGraphics gives the frontmost normal window (no run loop needed, so any thread may ask); Accessibility, which the
// app already needs for typing, gives its title.
#include "posix/foreground.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

namespace vc::platform {
namespace {

std::string utf8(CFTypeRef s) {
    if (!s || CFGetTypeID(s) != CFStringGetTypeID()) return {};
    const char* c = [(__bridge NSString*)s UTF8String];
    return c ? c : "";
}

std::string ax_title(pid_t pid) {
    std::string out;
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return out;
    AXUIElementSetMessagingTimeout(app, 0.5f);  // a hung program must not hold up push-to-talk
    CFTypeRef window = nullptr, title = nullptr;
    if (AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, &window) == kAXErrorSuccess && window &&
        AXUIElementCopyAttributeValue((AXUIElementRef)window, kAXTitleAttribute, &title) == kAXErrorSuccess)
        out = utf8(title);
    if (title) CFRelease(title);
    if (window) CFRelease(window);
    CFRelease(app);
    return out;
}

}  // namespace

Foreground foreground_window() {
    Foreground f;
    @autoreleasepool {
        CFArrayRef list = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
        if (!list) return f;
        for (NSDictionary* w in (__bridge NSArray*)list) {  // front to back
            if ([w[(__bridge NSString*)kCGWindowLayer] intValue] != 0) continue;  // menu bar, HUD, dock
            if ([w[(__bridge NSString*)kCGWindowAlpha] doubleValue] <= 0) continue;
            CGRect r = CGRectZero;
            CFDictionaryRef bounds = (__bridge CFDictionaryRef)w[(__bridge NSString*)kCGWindowBounds];
            if (!bounds || !CGRectMakeWithDictionaryRepresentation(bounds, &r) || r.size.width < 40 || r.size.height < 40)
                continue;
            const pid_t pid = [w[(__bridge NSString*)kCGWindowOwnerPID] intValue];
            f.window = [w[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
            f.process = utf8((__bridge CFTypeRef)w[(__bridge NSString*)kCGWindowOwnerName]);
            f.title = ax_title(pid);
            if (f.title.empty()) f.title = utf8((__bridge CFTypeRef)w[(__bridge NSString*)kCGWindowName]);
            f.x = (int)r.origin.x;
            f.y = (int)r.origin.y;
            f.width = (int)r.size.width;
            f.height = (int)r.size.height;
            break;
        }
        CFRelease(list);
    }
    return f;
}

}  // namespace vc::platform
