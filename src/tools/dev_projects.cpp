#include "tools/dev_projects.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <nlohmann/json.hpp>
#include <regex>

#include "tools/cancel.h"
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

std::vector<ConfigEntry> parse_config_list(const std::string& out) {
    std::vector<ConfigEntry> v;
    size_t pos = 0;
    auto next = [&](std::string& field) {
        size_t z = out.find('\0', pos);
        if (z == std::string::npos) return false;
        field = out.substr(pos, z - pos);
        pos = z + 1;
        return true;
    };
    std::string scope, kv;
    while (next(scope) && next(kv)) {
        size_t nl = kv.find('\n');
        v.push_back({scope, kv.substr(0, nl), nl == std::string::npos ? "" : kv.substr(nl + 1)});
    }
    return v;
}

bool config_key_is_harmless(const std::string& key) {
    // section[.subsection].name; git lower-cases the section and the name, not the subsection.
    size_t first = key.find('.'), last = key.rfind('.');
    if (first == std::string::npos) return false;
    std::string section = to_lower(key.substr(0, first)), name = to_lower(key.substr(last + 1));
    bool sub = last != first;
    auto one_of = [&](std::initializer_list<const char*> l) {
        return std::any_of(l.begin(), l.end(), [&](const char* s) { return name == s; });
    };
    if (section == "core")
        return !sub && one_of({"repositoryformatversion", "filemode", "bare", "logallrefupdates", "symlinks", "ignorecase",
                               "precomposeunicode", "autocrlf", "eol", "safecrlf", "longpaths", "quotepath", "untrackedcache",
                               "sparsecheckout", "sparsecheckoutcone", "splitindex", "commitgraph", "multipackindex",
                               "protectntfs", "protecthfs", "fscache", "compression", "abbrev", "excludesfile",
                               "attributesfile", "whitespace", "checkstat", "trustctime",
                               // always overridden on our command line:
                               "fsmonitor", "hookspath", "pager", "editor"});
    if (section == "remote")
        return one_of({"url", "fetch", "pushurl", "push", "prune", "prunetags", "tagopt", "gh-resolved", "promisor",
                       "partialclonefilter", "skipfetchall", "followremotehead", "mirror", "pushdefault"});
    if (section == "branch")
        return one_of({"remote", "merge", "rebase", "pushremote", "description", "vscode-merge-base", "gh-merge-base",
                       "github-pr-owner-number", "autosetupmerge", "autosetuprebase", "sort"});
    if (section == "submodule") return one_of({"url", "active", "branch", "path"});
    if (section == "credential") return one_of({"username", "provider", "usehttppath"});
    if (section == "user") return one_of({"name", "email", "signingkey"});
    if (section == "lfs") return one_of({"repositoryformatversion", "access", "locksverify"});
    if (section == "merge") return !sub && one_of({"conflictstyle", "ff"});
    if (section == "status") return !sub && one_of({"showuntrackedfiles", "relativepaths", "short", "branch"});
    return section == "extensions" || section == "gc" || section == "maintenance" || section == "pull" || section == "push" ||
           section == "fetch" || section == "color" || section == "advice" || section == "init" || section == "gui" ||
           section == "include" || section == "includeif";  // included keys are listed (and checked) themselves
}

std::vector<std::string> risky_config_keys(const std::vector<ConfigEntry>& entries) {
    std::vector<std::string> out;
    for (auto& e : entries) {
        if (e.scope == "system" || e.scope == "global" || e.scope == "command") continue;  // the user's own settings
        if (!config_key_is_harmless(e.key) && std::find(out.begin(), out.end(), e.key) == out.end()) out.push_back(e.key);
    }
    return out;
}

platform::ProcessResult run_git(const std::string& dir, const std::vector<std::string>& args, int timeout_ms,
                                size_t max_output) {
    std::string git = find_program("git", path_of(dir));
    if (git.empty()) {
        platform::ProcessResult r;
        r.error = "git was not found on PATH";
        return r;
    }
#ifdef _WIN32
    const char* no_hooks = "core.hooksPath=NUL";
#else
    const char* no_hooks = "core.hooksPath=/dev/null";
#endif
    std::vector<std::string> argv = {git, "--no-pager"};
    for (const char* c : {no_hooks, "core.fsmonitor=false", "core.quotepath=false", "submodule.recurse=false",
                          "fetch.recurseSubmodules=false", "protocol.ext.allow=never", "gc.auto=0", "maintenance.auto=false",
                          "safe.bareRepository=explicit", "log.showSignature=false"}) {
        argv.push_back("-c");
        argv.push_back(c);
    }
    argv.insert(argv.end(), args.begin(), args.end());
    platform::ProcessOptions o;
    o.working_dir = dir;
    o.timeout_ms = timeout_ms;
    o.max_output = max_output;
    o.cancel = tools::t_cancel;
    o.env = {{"GIT_TERMINAL_PROMPT", "0"},
             {"GCM_INTERACTIVE", "never"},
             {"SSH_ASKPASS_REQUIRE", "never"},
             {"GIT_OPTIONAL_LOCKS", "0"},  // status must not rewrite the index
             {"GIT_ALLOW_PROTOCOL", "https:http:ssh:git:file"}};  // no remote helper programs
    return platform::run_process(argv, o);
}

bool inspect_repo(const std::string& dir, std::vector<ConfigEntry>& config, std::vector<std::string>& risky, std::string& error) {
    auto r = run_git(dir, {"rev-parse", "--is-inside-work-tree"});
    if (!r.started) { error = r.error; return false; }
    if (r.exit_code != 0 || trim(r.output) != "true") {
        error = "That folder is not a git repository (" + trim(r.output) + ")";
        return false;
    }
    r = run_git(dir, {"config", "--list", "--show-scope", "-z", "--includes"}, 30000, 1 << 20);
    if (!r.started || r.exit_code != 0 || r.output.size() >= (1 << 20)) {
        error = "Could not read the repository's git configuration, so no git command was run.";
        return false;
    }
    config = parse_config_list(r.output);
    risky = risky_config_keys(config);
    return true;
}

std::string github_slug(const std::string& url) {
    static const std::regex re(
        "^(?:https://(?:[^/@]*@)?github\\.com/|git@github\\.com:|ssh://git@github\\.com(?::[0-9]+)?/)"
        "([A-Za-z0-9][A-Za-z0-9_-]*/[A-Za-z0-9._-]+?)(?:\\.git)?/?$");
    std::smatch m;
    return std::regex_match(url, m, re) ? m[1].str() : std::string();
}

}  // namespace vc::dev
