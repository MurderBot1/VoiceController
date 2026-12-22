#pragma once
// Long-term memory: short facts the user asked the assistant to remember. Stored in <app data>/memory.json, added to the
// system prompt, and editable in Settings > Memory. Secrets are refused.
#include <filesystem>
#include <string>
#include <vector>

namespace vc::memory {

struct Fact {
    int id = 0;
    std::string text;
};

constexpr size_t kMaxFacts = 100;
constexpr size_t kMaxFactLength = 300;

std::vector<Fact> load();
// Adds a fact (an identical one is not duplicated). Returns its id, or 0 with `error` set.
int add(const std::string& text, std::string* error);
// Removes by id ("3" or "#3") or by a piece of text that matches exactly one fact.
bool forget(const std::string& which, std::string* removed, std::string* error);
// Replaces everything (Settings editor: one fact per entry). Saves nothing if any entry is rejected.
bool replace_all(const std::vector<std::string>& texts, std::string* error);

// True for text that looks like a password, key, token, card number or similar. Never stored.
bool looks_like_secret(const std::string& text);
// True when the user's own words asked for something to be remembered.
bool request_asks_to_remember(const std::string& request);

std::string prompt_section();  // "" when there is nothing remembered

// Tests redirect storage to a temp file; pass an empty path to restore the default.
void set_storage_path_for_tests(const std::filesystem::path& p);

}  // namespace vc::memory
