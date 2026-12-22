#include "mac/typist_mac.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

namespace vc::dictation {

bool mac_focus_is_password() {
    if (IsSecureEventInputEnabled()) return true;
    AXUIElementRef system = AXUIElementCreateSystemWide();
    CFTypeRef focused = nullptr;
    bool password = false;
    if (AXUIElementCopyAttributeValue(system, kAXFocusedUIElementAttribute, &focused) == kAXErrorSuccess && focused) {
        CFTypeRef subrole = nullptr;
        if (AXUIElementCopyAttributeValue((AXUIElementRef)focused, kAXSubroleAttribute, &subrole) == kAXErrorSuccess &&
            subrole) {
            password = CFGetTypeID(subrole) == CFStringGetTypeID() &&
                       CFStringCompare((CFStringRef)subrole, kAXSecureTextFieldSubrole, 0) == kCFCompareEqualTo;
            CFRelease(subrole);
        }
        CFRelease(focused);
    }
    CFRelease(system);
    return password;
}

}  // namespace vc::dictation
