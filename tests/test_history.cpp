#include <chrono>
#include <filesystem>
#include <random>
#include <string>

#include "agent/history.h"
#include "test.h"

using namespace vc;
namespace fs = std::filesystem;

namespace {
// A name of its own per run: test binaries running side by side must not share (and delete) one file.
fs::path unique_history_path() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return fs::temp_directory_path() /
           ("vc_test_history_" + std::to_string(stamp) + "_" + std::to_string(std::random_device{}()) + ".json");
}

struct TempHistory {
    fs::path path = unique_history_path();
    TempHistory() { std::error_code ec; fs::remove(path, ec); history::set_storage_path_for_tests(path); }
    ~TempHistory() { history::set_storage_path_for_tests({}); std::error_code ec; fs::remove(path, ec); }
};
}  // namespace

TEST(history_roundtrip) {
    TempHistory t;
    CHECK(history::load().empty());
    history::Entry e;
    e.transcript = "turn it down";
    e.answer = "Done.";
    e.tools = {{"set_volume(level=30)", "Volume is 30%"}};
    e.duration_ms = 1234;
    e.provider = "ollama";
    e.model = "m";
    history::add(e);
    history::Entry f;
    f.transcript = "broken";
    f.error = "HTTP 500";
    history::add(f);
    auto all = history::load();
    CHECK(all.size() == 2);
    CHECK(all[0].ok() && all[0].transcript == "turn it down" && all[0].tools.size() == 1 && all[0].tools[0].result == "Volume is 30%");
    CHECK(all[0].duration_ms == 1234 && all[0].timestamp > 0);
    CHECK(!all[1].ok() && all[1].error == "HTTP 500");
    history::clear();
    CHECK(history::load().empty());
}

TEST(history_is_capped_and_truncates_long_text) {
    TempHistory t;
    for (size_t i = 0; i < history::kMaxEntries + 5; ++i) {
        history::Entry e;
        e.transcript = "q" + std::to_string(i);
        e.answer = std::string(5000, 'x');
        history::add(e);
    }
    auto all = history::load();
    CHECK(all.size() == history::kMaxEntries);
    CHECK(all.front().transcript == "q5" && all.back().transcript == "q" + std::to_string(history::kMaxEntries + 4));
    CHECK(all.back().answer.size() < 2100);
}

TEST(history_time_format) {
    long long now = 1800000000;  // fixed instant; labels are relative to it
    CHECK(history::format_time(now - 30, now).rfind("Today ", 0) == 0 || history::format_time(now - 30, now).rfind("Yesterday ", 0) == 0);
    CHECK(history::format_time(now - 10 * 86400, now).find(',') != std::string::npos);
}
