// API key storage for macOS and Linux (Windows uses Credential Manager in app/secrets.cpp). No helper programs.
//   macOS: login keychain (Security framework, generic password, service "VoiceController").
//   Linux: the desktop's secret service through libsecret, loaded at run time when it is there.
//   Fallback on both: a 0600 file in app_dir() (see app/secrets_file.h for the security trade-off).
// The attributes match what earlier versions stored with `security` / `secret-tool`, so saved keys are still found.
// macOS asks once before handing such an older key to the app.
#include "app/secrets.h"
#include "app/secrets_file.h"
#include "util.h"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#else
#include <dlfcn.h>
#endif

namespace vc::secrets {
namespace {

#ifdef __APPLE__
CFStringRef cf(const std::string& s) { return CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingUTF8); }

// {class: generic password, service, account}; the caller releases it.
CFMutableDictionaryRef query(const std::string& provider) {
    CFMutableDictionaryRef q =
        CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, CFSTR("VoiceController"));
    if (CFStringRef a = cf(provider)) {
        CFDictionarySetValue(q, kSecAttrAccount, a);
        CFRelease(a);
    }
    return q;
}

bool os_set(const std::string& provider, const std::string& key) {
    CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(key.data()), static_cast<CFIndex>(key.size()));
    CFMutableDictionaryRef q = query(provider);
    CFDictionarySetValue(q, kSecValueData, data);
    OSStatus st = SecItemAdd(q, nullptr);
    if (st == errSecDuplicateItem) {
        CFDictionaryRemoveValue(q, kSecValueData);
        const void* k[] = {kSecValueData};
        const void* v[] = {data};
        CFDictionaryRef change =
            CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        st = SecItemUpdate(q, change);
        CFRelease(change);
    }
    CFRelease(q);
    CFRelease(data);
    return st == errSecSuccess;
}

std::string os_get(const std::string& provider) {
    CFMutableDictionaryRef q = query(provider);
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFTypeRef out = nullptr;
    std::string key;
    if (SecItemCopyMatching(q, &out) == errSecSuccess && out) {
        CFDataRef d = static_cast<CFDataRef>(out);
        key.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(d)), static_cast<size_t>(CFDataGetLength(d)));
        CFRelease(out);
    }
    CFRelease(q);
    return key;
}

// Looks at the item's attributes only, which never prompts.
bool os_has(const std::string& provider) {
    CFMutableDictionaryRef q = query(provider);
    const bool found = SecItemCopyMatching(q, nullptr) == errSecSuccess;
    CFRelease(q);
    return found;
}

void os_remove(const std::string& provider) {
    CFMutableDictionaryRef q = query(provider);
    SecItemDelete(q);
    CFRelease(q);
}
#else
// The parts of libsecret's C API we use (declared here so no development package is needed).
struct SecretSchema {
    const char* name;
    int flags;
    struct {
        const char* name;
        int type;
    } attributes[32];
    int reserved;
    void* reserved_pointers[7];
};

// flags 2 = SECRET_SCHEMA_DONT_MATCH_NAME: match by attributes, whoever stored the item.
const SecretSchema kSchema = {"org.freedesktop.Secret.Generic", 2, {{"service", 0}, {"account", 0}}, 0, {}};

struct LibSecret {
    int (*store)(const SecretSchema*, const char*, const char*, const char*, void*, void**, ...) = nullptr;
    char* (*lookup)(const SecretSchema*, void*, void**, ...) = nullptr;
    int (*clear)(const SecretSchema*, void*, void**, ...) = nullptr;
    void (*free)(char*) = nullptr;
    bool ok = false;

    LibSecret() {
        void* lib = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        store = reinterpret_cast<decltype(store)>(dlsym(lib, "secret_password_store_sync"));
        lookup = reinterpret_cast<decltype(lookup)>(dlsym(lib, "secret_password_lookup_sync"));
        clear = reinterpret_cast<decltype(clear)>(dlsym(lib, "secret_password_clear_sync"));
        free = reinterpret_cast<decltype(free)>(dlsym(lib, "secret_password_free"));
        ok = store && lookup && clear && free;
    }
};

const LibSecret& lib() {
    static const LibSecret l;
    return l;
}

bool os_set(const std::string& provider, const std::string& key) {
    if (!lib().ok) return false;
    const std::string label = "VoiceController " + provider;
    return lib().store(&kSchema, nullptr, label.c_str(), key.c_str(), nullptr, nullptr, "service", "VoiceController",
                       "account", provider.c_str(), static_cast<const char*>(nullptr)) != 0;
}

std::string os_get(const std::string& provider) {
    if (!lib().ok) return {};
    char* found = lib().lookup(&kSchema, nullptr, nullptr, "service", "VoiceController", "account", provider.c_str(),
                               static_cast<const char*>(nullptr));
    if (!found) return {};
    std::string key = found;
    lib().free(found);
    return key;
}

bool os_has(const std::string& provider) { return !os_get(provider).empty(); }

void os_remove(const std::string& provider) {
    if (!lib().ok) return;
    lib().clear(&kSchema, nullptr, nullptr, "service", "VoiceController", "account", provider.c_str(),
                static_cast<const char*>(nullptr));
}
#endif

}  // namespace

bool set_key(const std::string& provider, const std::string& key) {
    if (key.empty()) { remove_key(provider); return true; }
    if (os_set(provider, key)) {
        file::remove(app_dir(), provider);  // do not leave a stale plaintext copy behind
        return true;
    }
    return file::set(app_dir(), provider, key);  // fallback: no keychain / secret service available
}

std::string get_key(const std::string& provider) {
    std::string k = os_get(provider);
    return k.empty() ? file::get(app_dir(), provider) : k;
}

bool has_key(const std::string& provider) { return os_has(provider) || !file::get(app_dir(), provider).empty(); }

void remove_key(const std::string& provider) {
    os_remove(provider);
    file::remove(app_dir(), provider);
}

}  // namespace vc::secrets
