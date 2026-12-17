// macOS permission checks/prompts for the CGEventTap hotkey listener. C APIs only (no ARC / AppKit).
#include "mac/permissions_mac.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <spawn.h>
#include <sys/types.h>
#include <unistd.h>

namespace vc::platform::mac {
namespace {

void open_system_settings(const char* url) {
    pid_t pid = 0;
    char* const argv[] = {const_cast<char*>("/usr/bin/open"), const_cast<char*>(url), nullptr};
    // Failure is non-fatal: the permission text in the UI still tells the user where to go.
    posix_spawn(&pid, "/usr/bin/open", nullptr, nullptr, argv, *_NSGetEnviron());
}

}  // namespace

PermissionStatus check_permissions() {
    PermissionStatus s;
    s.accessibility = AXIsProcessTrusted();
    s.input_monitoring = CGPreflightListenEventAccess();
    return s;
}

void open_permission_settings(bool accessibility, bool input_monitoring) {
    if (!accessibility) {
        open_system_settings("x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility");
    } else if (!input_monitoring) {
        open_system_settings("x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent");
    }
}

PermissionStatus request_permissions() {
    PermissionStatus before = check_permissions();

    if (!before.accessibility) {
        const void* keys[] = {kAXTrustedCheckOptionPrompt};
        const void* values[] = {kCFBooleanTrue};
        CFDictionaryRef options = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
                                                     &kCFTypeDictionaryKeyCallBacks,
                                                     &kCFTypeDictionaryValueCallBacks);
        if (options) {
            AXIsProcessTrustedWithOptions(options);
            CFRelease(options);
        }
    }
    if (!before.input_monitoring) CGRequestListenEventAccess();

    bool missing_ax = !before.accessibility;
    bool missing_im = !before.input_monitoring;
    if (missing_ax || missing_im) open_permission_settings(before.accessibility, before.input_monitoring);
    return check_permissions();
}

}  // namespace vc::platform::mac
