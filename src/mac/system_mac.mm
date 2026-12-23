// macOS side of the system tools: CoreAudio (volume, outputs), CoreGraphics + DisplayServices (brightness), CoreWLAN
// and IOBluetooth (radios), system media keys, IOKit and Apple events (sleep, shut down, restart). No helper programs.
// Screen lock, appearance, brightness and Bluetooth power have no public API; the system's own private frameworks are
// looked up at run time, so a macOS release that drops one gives an error instead of a crash.
// macOS has no per-app volume control, so list_app_volumes and set_app_volume are not offered.
#import <AppKit/AppKit.h>
#import <CoreWLAN/CoreWLAN.h>
#include <ApplicationServices/ApplicationServices.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreServices/CoreServices.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "posix/system_tools.h"
#include "util.h"

namespace vc::tools::uniximpl {

int mac_media_key_for(const std::string& action);  // tools_mac.mm

namespace {

template <class F>
F framework_symbol(const char* framework, const char* symbol) {
    void* lib = dlopen(framework, RTLD_LAZY | RTLD_LOCAL);
    return lib ? reinterpret_cast<F>(dlsym(lib, symbol)) : nullptr;
}

// ---- audio ------------------------------------------------------------------------------------------------------

// kAudioHardwareServiceDeviceProperty_VirtualMainVolume (the SDKs disagree on its name).
constexpr AudioObjectPropertySelector kMainVolume = 'vmvc';

AudioObjectPropertyAddress address(AudioObjectPropertySelector s, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    return {s, scope, 0};  // element 0 = main
}

template <class T>
bool get_value(AudioObjectID obj, AudioObjectPropertyAddress a, T& value) {
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &value) == noErr;
}

template <class T>
bool set_value(AudioObjectID obj, AudioObjectPropertyAddress a, const T& value) {
    return AudioObjectSetPropertyData(obj, &a, 0, nullptr, sizeof(T), &value) == noErr;
}

AudioDeviceID default_output() {
    AudioDeviceID id = kAudioObjectUnknown;
    get_value(kAudioObjectSystemObject, address(kAudioHardwarePropertyDefaultOutputDevice), id);
    return id;
}

std::string read_volume(VolumeState& st) {
    const AudioDeviceID dev = default_output();
    if (dev == kAudioObjectUnknown) return "Error: no audio output device";
    Float32 v = 0;
    if (!get_value(dev, address(kMainVolume, kAudioDevicePropertyScopeOutput), v))
        return "Error: this output device has no volume control (set it on the device itself)";
    UInt32 mute = 0;
    get_value(dev, address(kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput), mute);
    st = {static_cast<int>(std::lround(v * 100.0f)), mute != 0, true};
    return "";
}

std::string set_volume(int percent) {
    const Float32 v = static_cast<Float32>(std::clamp(percent, 0, 100) / 100.0);
    return set_value(default_output(), address(kMainVolume, kAudioDevicePropertyScopeOutput), v)
               ? ""
               : "Error: could not set the system volume";
}

std::string set_mute(bool mute) {
    const UInt32 v = mute ? 1 : 0;
    return set_value(default_output(), address(kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput), v)
               ? ""
               : "Error: this output device cannot be muted";
}

std::string outputs(std::vector<AudioOutput>& out) {
    auto list = address(kAudioHardwarePropertyDevices);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &list, 0, nullptr, &size) != noErr)
        return "Error: could not list the audio devices";
    std::vector<AudioDeviceID> ids(size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &list, 0, nullptr, &size, ids.data()) != noErr)
        return "Error: could not list the audio devices";
    const AudioDeviceID def = default_output();
    for (AudioDeviceID id : ids) {
        auto streams = address(kAudioDevicePropertyStreams, kAudioDevicePropertyScopeOutput);
        UInt32 n = 0;
        if (AudioObjectGetPropertyDataSize(id, &streams, 0, nullptr, &n) != noErr || n == 0) continue;  // input only
        CFStringRef name = nullptr;
        if (!get_value(id, address(kAudioObjectPropertyName), name) || !name) continue;
        char buf[512] = {};
        CFStringGetCString(name, buf, sizeof(buf), kCFStringEncodingUTF8);
        CFRelease(name);
        out.push_back({std::to_string(id), buf, id == def});
    }
    return "";
}

std::string set_output(const std::string& id) {
    const AudioDeviceID dev = static_cast<AudioDeviceID>(std::stoul(id));
    if (!set_value(kAudioObjectSystemObject, address(kAudioHardwarePropertyDefaultOutputDevice), dev))
        return "Error: macOS did not switch the audio output";
    set_value(kAudioObjectSystemObject, address(kAudioHardwarePropertyDefaultSystemOutputDevice), dev);  // alert sounds
    return "";
}

// ---- brightness -------------------------------------------------------------------------------------------------

std::vector<Screen> screens() {
    static const char* kDisplayServices = "/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices";
    static const auto get = framework_symbol<int (*)(CGDirectDisplayID, float*)>(kDisplayServices, "DisplayServicesGetBrightness");
    static const auto set = framework_symbol<int (*)(CGDirectDisplayID, float)>(kDisplayServices, "DisplayServicesSetBrightness");
    std::vector<Screen> out;
    if (!get || !set) return out;
    CGDirectDisplayID ids[16];
    uint32_t n = 0;
    if (CGGetActiveDisplayList(16, ids, &n) != kCGErrorSuccess) return out;
    for (uint32_t i = 0; i < n; ++i) {
        const CGDirectDisplayID id = ids[i];
        float level = 0;
        if (get(id, &level) != 0) continue;  // displays the system cannot dim (most third-party monitors)
        Screen s;
        s.builtin = CGDisplayIsBuiltin(id);
        s.percent = static_cast<int>(std::lround(level * 100.0f));
        s.set = [id](int pct) { return set(id, static_cast<float>(pct / 100.0)) == 0; };
        out.push_back(std::move(s));
    }
    return out;
}

// ---- Wi-Fi / Bluetooth ------------------------------------------------------------------------------------------

const char* kIOBluetooth = "/System/Library/Frameworks/IOBluetooth.framework/IOBluetooth";

std::string radios(std::vector<Radio>& out) {
    @autoreleasepool {
        CWInterface* wifi = [[CWWiFiClient sharedWiFiClient] interface];
        if (wifi) out.push_back({"wifi", [wifi powerOn] == YES});
    }
    static const auto state = framework_symbol<int (*)()>(kIOBluetooth, "IOBluetoothPreferenceGetControllerPowerState");
    static const auto present = framework_symbol<int (*)()>(kIOBluetooth, "IOBluetoothPreferencesAvailable");
    if (state && (!present || present())) out.push_back({"bluetooth", state() != 0});
    return "";
}

std::string set_radio(const std::string& kind, bool on) {
    if (kind == "wifi") {
        @autoreleasepool {
            CWInterface* wifi = [[CWWiFiClient sharedWiFiClient] interface];
            if (!wifi) return "Error: this Mac has no Wi-Fi radio";
            NSError* error = nil;
            if ([wifi setPower:on error:&error]) return "";
            return std::string("Error: could not change Wi-Fi: ") + (error ? [[error localizedDescription] UTF8String] : "refused");
        }
    }
    static const auto set = framework_symbol<void (*)(int)>(kIOBluetooth, "IOBluetoothPreferenceSetControllerPowerState");
    static const auto state = framework_symbol<int (*)()>(kIOBluetooth, "IOBluetoothPreferenceGetControllerPowerState");
    if (!set || !state) return "Error: this version of macOS does not allow switching Bluetooth from an app";
    set(on ? 1 : 0);
    for (int i = 0; i < 50; ++i) {  // it takes a moment
        if ((state() != 0) == on) return "";
        usleep(100000);
    }
    return "Error: macOS did not change Bluetooth (allow VoiceController under Privacy & Security > Bluetooth)";
}

// ---- media keys, lock -------------------------------------------------------------------------------------------

std::string media(const std::string& action) {
    const int key = mac_media_key_for(action);
    if (key < 0) return "Error: the stop media key is not available on macOS";
    if (!AXIsProcessTrusted())
        return "Error: Accessibility permission is required (System Settings > Privacy & Security > Accessibility)";
    @autoreleasepool {
        for (int down = 1; down >= 0; --down) {
            // A system-defined event, subtype 8: data1 = key << 16 | (0xA down, 0xB up) << 8.
            const int state = down ? 0xA : 0xB;
            NSEvent* e = [NSEvent otherEventWithType:NSEventTypeSystemDefined
                                            location:NSZeroPoint
                                       modifierFlags:static_cast<NSEventModifierFlags>(state << 8)
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:8
                                               data1:(key << 16) | (state << 8)
                                               data2:-1];
            if (!e || ![e CGEvent]) return "Error: could not send the media key";
            CGEventPost(kCGHIDEventTap, [e CGEvent]);
        }
    }
    return "Sent " + action;
}

std::string lock_session() {
    static const auto lock = framework_symbol<int (*)()>("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login",
                                                         "SACLockScreenImmediate");
    if (!lock) return "Error: this version of macOS does not allow locking from an app (press Control-Command-Q)";
    return lock() == 0 ? "" : "Error: could not lock";
}

// ---- dark mode --------------------------------------------------------------------------------------------------

const char* kSkyLight = "/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight";

std::string read_dark(bool& dark) {
    CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
    CFPropertyListRef v = CFPreferencesCopyAppValue(CFSTR("AppleInterfaceStyle"), kCFPreferencesAnyApplication);
    dark = v && CFGetTypeID(v) == CFStringGetTypeID() && CFStringCompare((CFStringRef)v, CFSTR("Dark"), 0) == kCFCompareEqualTo;
    if (v) CFRelease(v);
    return "";
}

std::string write_dark(bool dark) {
    static const auto set = framework_symbol<void (*)(bool)>(kSkyLight, "SLSSetAppearanceThemeLegacy");
    static const auto get = framework_symbol<bool (*)()>(kSkyLight, "SLSGetAppearanceThemeLegacy");
    if (!set || !get) return "Error: this version of macOS does not allow switching the appearance from an app";
    set(dark);
    return get() == dark ? "" : "Error: could not change the theme";
}

// ---- power ------------------------------------------------------------------------------------------------------

std::string power_check(const std::string& action) {
    if (action == "hibernate") return "Error: macOS has no separate hibernate command; use sleep";
    return "";
}

std::string power_now(const std::string& action) {
    if (action == "sleep") {
        const io_connect_t port = IOPMFindPowerManagement(MACH_PORT_NULL);
        if (!port) return "Error: could not sleep";
        const IOReturn r = IOPMSleepSystem(port);
        IOServiceClose(port);
        return r == kIOReturnSuccess ? "" : "Error: macOS could not sleep";
    }
    // The same request the Apple menu sends: apps are asked to quit and can stop it to save work.
    const ProcessSerialNumber system = {0, kSystemProcess};
    AEAddressDesc target = {typeNull, nullptr};
    AppleEvent event = {typeNull, nullptr}, reply = {typeNull, nullptr};
    OSStatus err = AECreateDesc(typeProcessSerialNumber, &system, sizeof(system), &target);
    if (err == noErr)
        err = AECreateAppleEvent(kCoreEventClass, action == "restart" ? AEEventID(kAERestart) : AEEventID(kAEShutDown), &target,
                                 kAutoGenerateReturnID, kAnyTransactionID, &event);
    if (err == noErr) err = AESendMessage(&event, &reply, kAENoReply, kAEDefaultTimeout);
    AEDisposeDesc(&event);
    AEDisposeDesc(&reply);
    AEDisposeDesc(&target);
    return err == noErr ? "" : "Error: could not " + action + " (macOS error " + std::to_string(err) + ")";
}

}  // namespace

SystemBackend native_system_backend() {
    SystemBackend b;
    b.machine = "Mac";
    b.screens = screens;
    b.radios = radios;
    b.set_radio = set_radio;
    b.outputs = outputs;
    b.set_output = set_output;
    b.volume = read_volume;
    b.set_volume = set_volume;
    b.set_mute = set_mute;
    b.media = media;
    b.lock = lock_session;
    b.dark = read_dark;
    b.set_dark = write_dark;
    b.power_check = power_check;
    b.power = power_now;
    return b;
}

}  // namespace vc::tools::uniximpl
