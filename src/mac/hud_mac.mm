// Tiny AppKit helper for the Qt HUD overlay (A09 qt-shell): makes the Qt window a non-activating floating panel that
// joins all Spaces and stays visible next to full-screen apps. Called from HudOverlay::showEvent with the NSView*
// returned by QWidget::winId(). Compiled into vc_unix_platform on macOS only (cmake/modules/qt.cmake).
// No ARC: plain AppKit calls and an explicit autorelease pool.
#import <AppKit/AppKit.h>

extern "C" void vc_mac_configure_hud_window(void* ns_view, bool on_all_spaces) {
    @autoreleasepool {
        if (!ns_view) return;
        NSView* view = (__bridge NSView*)ns_view;
        NSWindow* window = [view window];
        if (!window) return;
        if (on_all_spaces) {
            window.collectionBehavior = window.collectionBehavior | NSWindowCollectionBehaviorCanJoinAllSpaces |
                                        NSWindowCollectionBehaviorFullScreenAuxiliary |
                                        NSWindowCollectionBehaviorStationary |
                                        NSWindowCollectionBehaviorIgnoresCycle;
        }
        window.level = NSFloatingWindowLevel;
        window.hidesOnDeactivate = NO;
        window.opaque = NO;
        window.backgroundColor = [NSColor clearColor];
        window.hasShadow = NO;
        window.ignoresMouseEvents = NO;
    }
}
