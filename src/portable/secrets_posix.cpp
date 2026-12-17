// API key storage for macOS and Linux (Windows uses Credential Manager in app/secrets.cpp).
//   macOS: login keychain through the `security` CLI (generic password, service "VoiceController").
//   Linux: libsecret through `secret-tool`, when installed and a secret service is running.
//   Fallback on both: a 0600 file in app_dir() (see app/secrets_file.h for the security trade-off).
// Known limitation: the macOS `security -w <password>` form puts the key in the process argument list for a few
// milliseconds. The CLI offers no stdin form for non-interactive use.
#include "app/secrets.h"
#include "app/secrets_file.h"
#include "platform/process.h"
#include "util.h"

namespace vc::secrets {
namespace {

platform::ProcessOptions opts(const std::string& stdin_data = {}) {
    platform::ProcessOptions o;
    o.timeout_ms = 10000;
    o.max_output = 4096;
    o.stdin_data = stdin_data;
    return o;
}

#ifdef __APPLE__
constexpr const char* kService = "VoiceController";

bool os_set(const std::string& provider, const std::string& key) {
    auto r = platform::run_process({"security", "add-generic-password", "-U", "-s", kService, "-a", provider, "-w", key}, opts());
    return r.started && r.exit_code == 0;
}
std::string os_get(const std::string& provider) {
    auto r = platform::run_process({"security", "find-generic-password", "-s", kService, "-a", provider, "-w"}, opts());
    if (!r.started || r.exit_code != 0) return {};
    return trim(r.output);
}
void os_remove(const std::string& provider) {
    platform::run_process({"security", "delete-generic-password", "-s", kService, "-a", provider}, opts());
}
#else
bool os_set(const std::string& provider, const std::string& key) {
    auto r = platform::run_process({"secret-tool", "store", "--label=VoiceController " + provider, "service", "VoiceController",
                                    "account", provider},
                                   opts(key));
    return r.started && r.exit_code == 0;
}
std::string os_get(const std::string& provider) {
    auto r = platform::run_process({"secret-tool", "lookup", "service", "VoiceController", "account", provider}, opts());
    if (!r.started || r.exit_code != 0) return {};
    return r.output;  // secret-tool prints the secret without a trailing newline
}
void os_remove(const std::string& provider) {
    platform::run_process({"secret-tool", "clear", "service", "VoiceController", "account", provider}, opts());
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

bool has_key(const std::string& provider) { return !get_key(provider).empty(); }

void remove_key(const std::string& provider) {
    os_remove(provider);
    file::remove(app_dir(), provider);
}

}  // namespace vc::secrets
