// Plugin tools: manifest validation, storage and registration. See docs/PLUGIN_TOOLS.md.
#include "tools/plugins.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <regex>
#include <set>

#include "platform/process.h"
#include "util.h"

namespace vc::plugins {
namespace {

using nlohmann::json;

constexpr int kDefaultTimeoutMs = 20000, kMaxTimeoutMs = 120000;
constexpr int kDefaultMaxOutput = 4000, kMaxMaxOutput = 20000;
constexpr size_t kMaxSource = 8000;

std::mutex g_dir_mu;
std::filesystem::path g_dir_override;

#if defined(_WIN32)
constexpr const char* kOsKey = "windows";
#elif defined(__APPLE__)
constexpr const char* kOsKey = "macos";
#else
constexpr const char* kOsKey = "linux";
#endif

bool fail(std::string* err, const std::string& msg) {
    if (err) *err = msg;
    return false;
}

const std::regex& placeholder_re() {
    static const std::regex re(R"(\{\{([A-Za-z_][A-Za-z0-9_]*)\}\})");
    return re;
}

std::string clip(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t k = n;
    while (k > 0 && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80) --k;
    return s.substr(0, k) + "...";
}

// String form of one argument value.
std::string value_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_null()) return "";
    return v.dump();
}

std::string substitute(const std::string& tmpl, const json& args) {
    std::string out;
    auto begin = std::sregex_iterator(tmpl.begin(), tmpl.end(), placeholder_re());
    size_t last = 0;
    for (auto it = begin; it != std::sregex_iterator(); ++it) {
        out.append(tmpl, last, (size_t)it->position() - last);
        std::string name = (*it)[1];
        if (args.is_object() && args.contains(name)) out += value_string(args[name]);
        last = (size_t)(it->position() + it->length());
    }
    out.append(tmpl, last, std::string::npos);
    return out;
}

bool validate_command_element(const std::string& s, const json& props, bool is_argv0, std::string* err) {
    for (auto it = std::sregex_iterator(s.begin(), s.end(), placeholder_re()); it != std::sregex_iterator(); ++it) {
        std::string n = (*it)[1];
        if (is_argv0) return fail(err, "placeholders are not allowed in the program name (argv[0])");
        if (!props.contains(n)) return fail(err, "placeholder {{" + n + "}} does not match a declared parameter");
    }
    return true;
}

// Picks the argv for this OS (exact key, then "default"); returns nullptr when unavailable.
const json* pick_command(const json& cmd) {
    if (!cmd.is_object()) return nullptr;
    if (cmd.contains(kOsKey)) return &cmd[kOsKey];
    if (cmd.contains("default")) return &cmd["default"];
    return nullptr;
}

std::string quote_for_display(const std::string& a) {
    if (!a.empty() && a.find_first_of(" \t\"'") == std::string::npos) return a;
    std::string o = "\"";
    for (char c : a) { if (c == '"') o += '\\'; o += c; }
    return o + "\"";
}

std::string join_display(const std::vector<std::string>& argv) {
    std::string s;
    for (size_t i = 0; i < argv.size(); ++i) { if (i) s += ' '; s += quote_for_display(argv[i]); }
    return s;
}

std::string finish(const platform::ProcessResult& res, int timeout_ms) {
    if (!res.started) return "Error: " + (res.error.empty() ? std::string("could not start the program") : res.error);
    std::string out = res.output.empty() ? "(no output)" : res.output;
    if (res.timed_out) return "Timed out after " + std::to_string(timeout_ms / 1000) + " s (process killed). Partial output:\n" + out;
    if (res.exit_code != 0) return out + "\n(exit code " + std::to_string(res.exit_code) + ")";
    return out;
}

std::string param_error(const json& manifest, const json& args) {
    if (!args.is_object() && !args.is_null()) return "Error: arguments must be an object";
    if (manifest["parameters"].contains("required"))
        for (auto& r : manifest["parameters"]["required"]) {
            std::string n = r.get<std::string>();
            if (!args.is_object() || !args.contains(n) || args[n].is_null()) return "Error: missing required parameter '" + n + "'";
        }
    return "";
}

struct Interp {
    std::vector<std::string> prefix;  // program + flags that come before the script path
};

std::vector<Interp> interpreters(const std::string& lang) {
    if (lang == "python") {
        std::vector<Interp> v = {{{"python3"}}, {{"python"}}};
#ifdef _WIN32
        v.push_back({{"py", "-3"}});
#endif
        return v;
    }
    if (lang == "node") return {{{"node"}}};
    return {{{"pwsh", "-NoProfile", "-NonInteractive", "-File"}}};  // pwsh
}

const char* script_ext(const std::string& lang) { return lang == "python" ? ".py" : lang == "node" ? ".js" : ".ps1"; }

std::atomic<unsigned> g_tmp_counter{0};

std::string run_script(const json& manifest, const json& args) {
    const json& run = manifest["run"];
    const json& sc = run["script"];
    std::string lang = sc["language"].get<std::string>();
    int timeout = run.value("timeout_ms", kDefaultTimeoutMs);
    platform::ProcessOptions po;
    po.timeout_ms = timeout;
    po.max_output = (size_t)run.value("max_output", kDefaultMaxOutput);
    if (run.contains("cwd")) po.working_dir = run["cwd"].get<std::string>();
    po.stdin_data = (args.is_object() ? args : json::object()).dump();
    if (args.is_object())
        for (auto it = args.begin(); it != args.end(); ++it) {
            std::string k = it.key();
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)std::toupper(c); });
            po.env.emplace_back("VC_ARG_" + k, value_string(it.value()));
        }
    if (lang == "python") {
        po.env.emplace_back("PYTHONIOENCODING", "utf-8");
        po.env.emplace_back("PYTHONUTF8", "1");
    }

    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path tmp = std::filesystem::temp_directory_path() /
        ("vc_plugin_" + std::to_string(stamp) + "_" + std::to_string(g_tmp_counter++) + script_ext(lang));
    std::string source = sc["source"].get<std::string>();
    if (lang == "pwsh") source = "\xEF\xBB\xBF" + source;  // BOM so Windows PowerShell-style hosts read UTF-8
    if (!write_text_file(tmp, source)) return "Error: could not write the temporary script file";

    std::string result;
    platform::ProcessResult res;
    for (auto& in : interpreters(lang)) {
        std::vector<std::string> argv = in.prefix;
        argv.push_back(narrow(tmp.wstring()));
        res = platform::run_process(argv, po);
        bool stub = res.started && res.exit_code == 9009;  // cmd's "command not found"-style codes / Store alias stub
        if (res.started && !stub) break;
        if (!res.started) res.error = "interpreter for '" + lang + "' not found on PATH (" + in.prefix[0] + ")";
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return finish(res, timeout);
}

std::string run_command(const json& manifest, const json& args, const json& argv_tmpl) {
    const json& run = manifest["run"];
    int timeout = run.value("timeout_ms", kDefaultTimeoutMs);
    platform::ProcessOptions po;
    po.timeout_ms = timeout;
    po.max_output = (size_t)run.value("max_output", kDefaultMaxOutput);
    if (run.contains("cwd")) po.working_dir = run["cwd"].get<std::string>();
    std::vector<std::string> argv;
    for (auto& e : argv_tmpl) argv.push_back(substitute(e.get<std::string>(), args));
    return finish(platform::run_process(argv, po), timeout);
}

tools::Tier tier_of(const json& m) {
    std::string t = m.value("tier", "confirm");
    if (t == "safe") return tools::Tier::Safe;
    if (t == "moderate") return tools::Tier::Moderate;
    return tools::Tier::Confirm;
}

tools::Tool make_tool(const json& m) {
    tools::Tool t;
    t.name = m["name"].get<std::string>();
    t.description = m["description"].get<std::string>();
    t.parameters = m["parameters"];
    t.tier = tier_of(m);
    t.source = "plugin";
    const bool is_script = m["run"]["type"] == "script";
    t.run = [m, is_script](const json& args) -> std::string {
        std::string pe = param_error(m, args);
        if (!pe.empty()) return pe;
        if (is_script) return run_script(m, args);
        const json* argv = pick_command(m["run"]["command"]);
        if (!argv) return "Error: this tool is not available on this OS";
        return run_command(m, args, *argv);
    };
    t.describe = [m, is_script](const json& args) -> std::string {
        std::string head = "Plugin tool '" + m["name"].get<std::string>() + "'";
        if (is_script) {
            const json& sc = m["run"]["script"];
            return head + " will run this " + sc["language"].get<std::string>() + " script (arguments: " +
                   clip((args.is_object() ? args : json::object()).dump(), 300) + "):\n" + clip(sc["source"].get<std::string>(), 700);
        }
        const json* argv = pick_command(m["run"]["command"]);
        if (!argv) return head + " (not available on this OS)";
        std::vector<std::string> v;
        for (auto& e : *argv) v.push_back(substitute(e.get<std::string>(), args));
        return head + " will run:\n" + clip(join_display(v), 700);
    };
    return t;
}

}  // namespace

static std::filesystem::path& override_ref() { return g_dir_override; }

void set_tools_dir_for_tests(const std::filesystem::path& dir) {
    std::lock_guard<std::mutex> lk(g_dir_mu);
    override_ref() = dir;
}

std::filesystem::path tools_dir() {
    std::filesystem::path d;
    {
        std::lock_guard<std::mutex> lk(g_dir_mu);
        d = g_dir_override;
    }
    if (d.empty()) d = app_dir() / "tools";
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}

bool validate(const json& m, std::string* err) {
    if (!m.is_object()) return fail(err, "manifest must be a JSON object");

    if (!m.contains("name") || !m["name"].is_string()) return fail(err, "'name' is required (string)");
    static const std::regex name_re("^[a-z][a-z0-9_]{1,39}$");
    const std::string name = m["name"].get<std::string>();
    if (!std::regex_match(name, name_re)) return fail(err, "'name' must match ^[a-z][a-z0-9_]{1,39}$");

    if (!m.contains("description") || !m["description"].is_string()) return fail(err, "'description' is required (string)");
    size_t dl = m["description"].get<std::string>().size();
    if (dl < 1 || dl > 400) return fail(err, "'description' must be 1-400 characters");

    for (const char* k : {"version", "author"})
        if (m.contains(k) && !m[k].is_string()) return fail(err, std::string("'") + k + "' must be a string");

    if (!m.contains("parameters") || !m["parameters"].is_object()) return fail(err, "'parameters' is required (JSON Schema object)");
    const json& p = m["parameters"];
    if (p.value("type", "") != "object") return fail(err, "parameters.type must be \"object\"");
    json props = json::object();
    if (p.contains("properties")) {
        if (!p["properties"].is_object()) return fail(err, "parameters.properties must be an object");
        props = p["properties"];
    }
    if (props.size() > 10) return fail(err, "parameters.properties may have at most 10 entries");
    static const std::regex pname_re("^[A-Za-z_][A-Za-z0-9_]*$");
    static const std::set<std::string> types = {"string", "integer", "number", "boolean"};
    for (auto it = props.begin(); it != props.end(); ++it) {
        if (!std::regex_match(it.key(), pname_re)) return fail(err, "parameter name '" + it.key() + "' must match [A-Za-z_][A-Za-z0-9_]*");
        if (!it.value().is_object() || !it.value().contains("type") || !it.value()["type"].is_string() ||
            !types.count(it.value()["type"].get<std::string>()))
            return fail(err, "parameter '" + it.key() + "' must have type string, integer, number or boolean");
    }
    if (p.contains("required")) {
        if (!p["required"].is_array()) return fail(err, "parameters.required must be an array");
        for (auto& r : p["required"]) {
            if (!r.is_string() || !props.contains(r.get<std::string>()))
                return fail(err, "parameters.required references an unknown parameter");
        }
    }

    if (m.contains("tier")) {
        if (!m["tier"].is_string()) return fail(err, "'tier' must be a string");
        std::string t = m["tier"].get<std::string>();
        if (t != "safe" && t != "moderate" && t != "confirm") return fail(err, "'tier' must be safe, moderate or confirm");
    }

    if (!m.contains("run") || !m["run"].is_object()) return fail(err, "'run' is required (object)");
    const json& run = m["run"];
    if (!run.contains("type") || !run["type"].is_string()) return fail(err, "run.type is required (command or script)");
    const std::string type = run["type"].get<std::string>();

    if (run.contains("timeout_ms")) {
        if (!run["timeout_ms"].is_number_integer() || run["timeout_ms"].get<long long>() < 1 || run["timeout_ms"].get<long long>() > kMaxTimeoutMs)
            return fail(err, "run.timeout_ms must be an integer 1-120000");
    }
    if (run.contains("max_output")) {
        if (!run["max_output"].is_number_integer() || run["max_output"].get<long long>() < 1 || run["max_output"].get<long long>() > kMaxMaxOutput)
            return fail(err, "run.max_output must be an integer 1-20000");
    }
    if (run.contains("cwd") && (!run["cwd"].is_string() || run["cwd"].get<std::string>().empty()))
        return fail(err, "run.cwd must be a non-empty string");

    if (type == "command") {
        if (!run.contains("command") || !run["command"].is_object() || run["command"].empty())
            return fail(err, "run.command must be an object mapping windows/macos/linux/default to argv arrays");
        for (auto it = run["command"].begin(); it != run["command"].end(); ++it) {
            const std::string& k = it.key();
            if (k != "windows" && k != "macos" && k != "linux" && k != "default")
                return fail(err, "run.command key '" + k + "' must be windows, macos, linux or default");
            const json& argv = it.value();
            if (!argv.is_array() || argv.empty()) return fail(err, "run.command." + k + " must be a non-empty array of strings");
            for (size_t i = 0; i < argv.size(); ++i) {
                if (!argv[i].is_string()) return fail(err, "run.command." + k + " entries must be strings");
                std::string s = argv[i].get<std::string>();
                if (i == 0 && s.empty()) return fail(err, "run.command." + k + "[0] (the program) must not be empty");
                std::string e;
                if (!validate_command_element(s, props, i == 0, &e)) return fail(err, "run.command." + k + ": " + e);
            }
        }
    } else if (type == "script") {
        if (!run.contains("script") || !run["script"].is_object()) return fail(err, "run.script is required for type \"script\"");
        const json& sc = run["script"];
        if (!sc.contains("language") || !sc["language"].is_string()) return fail(err, "run.script.language is required");
        std::string lang = sc["language"].get<std::string>();
        if (lang != "python" && lang != "node" && lang != "pwsh") return fail(err, "run.script.language must be python, node or pwsh");
        if (!sc.contains("source") || !sc["source"].is_string()) return fail(err, "run.script.source is required (string)");
        size_t n = sc["source"].get<std::string>().size();
        if (n < 1 || n > kMaxSource) return fail(err, "run.script.source must be 1-8000 characters");
    } else {
        return fail(err, "run.type must be \"command\" or \"script\"");
    }
    return true;
}

bool save_tool(const json& manifest, std::string* err) {
    if (!validate(manifest, err)) return false;
    auto path = tools_dir() / (manifest["name"].get<std::string>() + ".json");
    if (!write_text_file(path, manifest.dump(2))) return fail(err, "could not write " + narrow(path.wstring()));
    return true;
}

bool remove_tool(const std::string& name, std::string* err) {
    static const std::regex name_re("^[a-z][a-z0-9_]{1,39}$");
    if (!std::regex_match(name, name_re)) return fail(err, "invalid tool name");
    auto path = tools_dir() / (name + ".json");
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return fail(err, "no plugin tool named '" + name + "'");
    if (!std::filesystem::remove(path, ec) || ec) return fail(err, "could not delete " + narrow(path.wstring()));
    return true;
}

namespace {
// Reads every *.json in the tools dir (sorted by file name). `cb(file_name, parsed_json_or_null, parse_error)`.
template <class F>
void for_each_file(F cb) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(tools_dir(), ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == ".json") files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (auto& f : files) {
        std::string text, name = narrow(f.filename().wstring());
        if (!read_text_file(f, text)) { cb(name, json(), "could not read file"); continue; }
        if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
        auto j = json::parse(text, nullptr, false);
        if (j.is_discarded()) cb(name, json(), "invalid JSON");
        else cb(name, j, "");
    }
}
}  // namespace

std::vector<json> list_manifests() {
    std::vector<json> out;
    for_each_file([&](const std::string&, const json& j, const std::string& perr) {
        std::string e;
        if (perr.empty() && validate(j, &e)) out.push_back(j);
    });
    return out;
}

LoadReport load_into(tools::Registry& reg) {
    LoadReport rep;
    reg.remove_source("plugin");
    std::set<std::string> seen;
    for_each_file([&](const std::string& file, const json& j, const std::string& perr) {
        if (!perr.empty()) { rep.errors.emplace_back(file, perr); return; }
        std::string e;
        if (!validate(j, &e)) { rep.errors.emplace_back(file, e); return; }
        const std::string name = j["name"].get<std::string>();
        if (reg.find(name)) { rep.errors.emplace_back(file, "'" + name + "' conflicts with a built-in tool and was not loaded"); return; }
        if (seen.count(name)) { rep.errors.emplace_back(file, "duplicate tool name '" + name + "'"); return; }
        if (j["run"]["type"] == "command" && !pick_command(j["run"]["command"])) {
            rep.errors.emplace_back(file, "not available on this OS");
            return;
        }
        seen.insert(name);
        reg.add(make_tool(j));
        rep.loaded.push_back(name);
    });
    return rep;
}

}  // namespace vc::plugins
