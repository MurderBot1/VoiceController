#pragma once
// Plain-file secret store, used as the FALLBACK on macOS/Linux when the OS keychain / libsecret is unavailable.
// SECURITY NOTE: keys are stored unencrypted in <dir>/secrets.json, protected only by file mode 0600. This is weaker
// than Windows Credential Manager / macOS Keychain / libsecret and exists so headless machines and CI still work.
// It is compiled on every OS so it can be unit-tested everywhere.
#include <filesystem>
#include <string>

namespace vc::secrets::file {
std::filesystem::path store_path(const std::filesystem::path& dir);
bool set(const std::filesystem::path& dir, const std::string& provider, const std::string& key);
std::string get(const std::filesystem::path& dir, const std::string& provider);  // empty if none
void remove(const std::filesystem::path& dir, const std::string& provider);
}  // namespace vc::secrets::file
