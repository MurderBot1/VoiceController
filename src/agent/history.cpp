#include "agent/history.h"

#include <ctime>
#include <mutex>
#include <nlohmann/json.hpp>

#include "util.h"

#ifdef _WIN32
#define vc_localtime(t, tm) localtime_s(tm, t)
#else
#define vc_localtime(t, tm) localtime_r(t, tm)
#endif

namespace vc::history {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::mutex g_mu;
fs::path g_override;
fs::path storage_path() { return g_override.empty() ? app_dir() / "conversations.json" : g_override; }

std::string cut(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

std::vector<Entry> load_unlocked() {
    std::vector<Entry> out;
    std::string text;
    if (!read_text_file(storage_path(), text)) return out;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("entries") || !j["entries"].is_array()) return out;
    for (auto& e : j["entries"]) {
        if (!e.is_object()) continue;
        Entry x;
        x.timestamp = e.value("ts", 0LL);
        x.transcript = e.value("transcript", "");
        x.answer = e.value("answer", "");
        x.error = e.value("error", "");
        x.duration_ms = e.value("duration_ms", 0);
        x.provider = e.value("provider", "");
        x.model = e.value("model", "");
        if (e.contains("tools") && e["tools"].is_array())
            for (auto& t : e["tools"]) x.tools.push_back({t.value("summary", ""), t.value("result", "")});
        out.push_back(std::move(x));
    }
    return out;
}

void save_unlocked(const std::vector<Entry>& all) {
    json arr = json::array();
    for (auto& x : all) {
        json tools = json::array();
        for (auto& t : x.tools) tools.push_back({{"summary", t.summary}, {"result", t.result}});
        arr.push_back({{"ts", x.timestamp}, {"transcript", x.transcript}, {"answer", x.answer}, {"error", x.error},
                       {"duration_ms", x.duration_ms}, {"provider", x.provider}, {"model", x.model}, {"tools", tools}});
    }
    write_text_file(storage_path(), json{{"version", 1}, {"entries", arr}}.dump(1));
}
}  // namespace

void set_storage_path_for_tests(const fs::path& p) { std::lock_guard<std::mutex> lk(g_mu); g_override = p; }

std::vector<Entry> load() { std::lock_guard<std::mutex> lk(g_mu); return load_unlocked(); }

void add(Entry e) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (e.timestamp == 0) e.timestamp = (long long)std::time(nullptr);
    e.transcript = cut(e.transcript, 1000);
    e.answer = cut(e.answer, 2000);
    e.error = cut(e.error, 500);
    for (auto& t : e.tools) { t.summary = cut(t.summary, 200); t.result = cut(t.result, 400); }
    auto all = load_unlocked();
    all.push_back(std::move(e));
    if (all.size() > kMaxEntries) all.erase(all.begin(), all.begin() + (all.size() - kMaxEntries));
    save_unlocked(all);
}

void clear() {
    std::lock_guard<std::mutex> lk(g_mu);
    save_unlocked({});
}

std::string format_time(long long ts, long long now) {
    std::time_t t = (std::time_t)ts, n = (std::time_t)now;
    std::tm tm{}, nm{};
    vc_localtime(&t, &tm);
    vc_localtime(&n, &nm);
    char buf[48];
    if (tm.tm_year == nm.tm_year && tm.tm_yday == nm.tm_yday) {
        std::strftime(buf, sizeof(buf), "Today %H:%M", &tm);
    } else {
        std::time_t y = n - 24 * 3600;
        std::tm ym{};
        vc_localtime(&y, &ym);
        if (tm.tm_year == ym.tm_year && tm.tm_yday == ym.tm_yday) std::strftime(buf, sizeof(buf), "Yesterday %H:%M", &tm);
        else std::strftime(buf, sizeof(buf), "%b %d, %H:%M", &tm);
    }
    return buf;
}

}  // namespace vc::history
