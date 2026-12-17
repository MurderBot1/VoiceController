#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace vc::history {

struct ToolStep {
    std::string summary;  // e.g. set_volume(level=30)
    std::string result;   // what the tool returned (truncated)
};

// One spoken command and what the assistant did with it.
struct Entry {
    long long timestamp = 0;  // unix seconds
    std::string transcript;
    std::string answer;       // final spoken/shown answer
    std::string error;        // set when the command failed
    std::vector<ToolStep> tools;
    int duration_ms = 0;      // from end of speech to final answer
    std::string provider;
    std::string model;
    bool ok() const { return error.empty(); }
};

constexpr size_t kMaxEntries = 200;

// Persisted in %LOCALAPPDATA%\VoiceController\conversations.json (newest last). Thread-safe.
std::vector<Entry> load();
void add(Entry e);
void clear();

// "Today 14:32", "Yesterday 09:05" or "Dec 16, 17:32".
std::string format_time(long long unix_seconds, long long now_unix_seconds);

// Tests redirect storage to a temp file; pass an empty path to restore the default.
void set_storage_path_for_tests(const std::filesystem::path& p);

}  // namespace vc::history
