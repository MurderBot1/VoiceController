#include "tools/dev_projects.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <nlohmann/json.hpp>

#include "util.h"

namespace vc::dev {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::mutex g_mu;
fs::path g_override;
fs::path storage_path() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_override.empty() ? app_dir() / "dev_projects.json" : g_override;
}

std::vector<std::string> string_array(const json& o, const char* key) {
    std::vector<std::string> out;
    if (!o.contains(key) || !o[key].is_array()) return out;
    for (auto& e : o[key]) {
        if (!e.is_string()) return {};  // a half-read command must never run
        out.push_back(e.get<std::string>());
    }
    return out;
}

fs::path path_of(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8_of(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
}  // namespace

void set_storage_path_for_tests(const fs::path& p) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_override = p;
}

Store load_store() {
    Store s;
    std::string text;
    if (!read_text_file(storage_path(), text)) return s;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return s;
    s.editor = string_array(j, "editor");
    if (j.contains("projects") && j["projects"].is_array())
        for (auto& e : j["projects"]) {
            if (!e.is_object() || !e.contains("name") || !e["name"].is_string() || !e.contains("path") || !e["path"].is_string())
                continue;
            Project p;
            p.name = e["name"].get<std::string>();
            p.path = e["path"].get<std::string>();
            p.build = string_array(e, "build");
            p.test = string_array(e, "test");
            if (e.contains("timeout_s") && e["timeout_s"].is_number_integer())
                p.timeout_s = std::clamp(e["timeout_s"].get<int>(), 10, 3600);
            s.projects.push_back(std::move(p));
        }
    return s;
}

bool save_store(const Store& s) {
    json arr = json::array();
    for (auto& p : s.projects)
        arr.push_back({{"name", p.name}, {"path", p.path}, {"build", p.build}, {"test", p.test}, {"timeout_s", p.timeout_s}});
    json j{{"version", 1}, {"editor", s.editor}, {"projects", arr}};
    return write_text_file(storage_path(), j.dump(2, ' ', false, json::error_handler_t::replace));
}

Project* find_project(Store& s, const std::string& name) {
    std::string want = to_lower(trim(name));
    for (auto& p : s.projects)
        if (to_lower(p.name) == want) return &p;
    return nullptr;
}

bool split_command(const std::string& line, std::vector<std::string>& argv, std::string& error) {
    argv.clear();
    std::string cur;
    bool have = false;
    char quote = 0;
    for (char c : line) {
        if ((unsigned char)c < 32 && c != '\t') { error = "The command must be a single line."; return false; }
        if (quote) {
            if (c == quote) quote = 0;
            else cur += c;
        } else if (c == '"' || c == '\'') {
            quote = c;
            have = true;
        } else if (c == ' ' || c == '\t') {
            if (have) { argv.push_back(cur); cur.clear(); have = false; }
        } else if (c == '|' || c == '&' || c == ';' || c == '<' || c == '>') {
            error = "Commands run without a shell, so pipes, redirects and '&&' do not work. Put them in a script and run that.";
            return false;
        } else {
            cur += c;
            have = true;
        }
    }
    if (quote) { error = "The command has an unclosed quote."; return false; }
    if (have) argv.push_back(cur);
    if (argv.empty() || argv[0].empty()) { error = "The command is empty."; return false; }
    return true;
}

bool is_inside(const fs::path& child, const fs::path& parent) {
    if (parent.empty()) return false;
    std::error_code ec;
    fs::path c = fs::weakly_canonical(child, ec);
    if (ec) c = child.lexically_normal();
    fs::path p = fs::weakly_canonical(parent, ec);
    if (ec) p = parent.lexically_normal();
    auto ci = c.begin();
    for (const auto& part : p) {
        if (part.empty()) continue;  // trailing separator
        if (ci == c.end()) return false;
#ifdef _WIN32
        if (to_lower(utf8_of(*ci)) != to_lower(utf8_of(part))) return false;
#else
        if (*ci != part) return false;
#endif
        ++ci;
    }
    return true;
}

std::string find_program(const std::string& name, const fs::path& avoid) {
    std::string path;
#ifdef _WIN32
    if (const wchar_t* e = _wgetenv(L"PATH")) path = narrow(e);
    const char sep = ';';
    std::vector<std::string> names;
    if (fs::path(path_of(name)).has_extension()) names = {name};
    else names = {name + ".exe", name + ".cmd", name + ".bat", name + ".com"};
#else
    if (const char* e = std::getenv("PATH")) path = e;
    const char sep = ':';
    std::vector<std::string> names = {name};
#endif
    size_t start = 0;
    while (start <= path.size()) {
        size_t stop = path.find(sep, start);
        if (stop == std::string::npos) stop = path.size();
        std::string dir = path.substr(start, stop - start);
        start = stop + 1;
        dir.erase(std::remove(dir.begin(), dir.end(), '"'), dir.end());
        fs::path d = path_of(dir);
        if (!d.is_absolute() || (!avoid.empty() && is_inside(d, avoid))) continue;
        for (auto& n : names) {
            std::error_code ec;
            fs::path f = d / path_of(n);
            if (fs::is_regular_file(f, ec)) return utf8_of(f);
        }
    }
    return {};
}

}  // namespace vc::dev
