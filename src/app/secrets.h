#pragma once
#include <string>

namespace vc::secrets {
// API keys live in Windows Credential Manager (target "VoiceController/<provider>"), never in config.json.
bool set_key(const std::string& provider, const std::string& key);
std::string get_key(const std::string& provider);  // empty if none
bool has_key(const std::string& provider);
void remove_key(const std::string& provider);
}  // namespace vc::secrets
