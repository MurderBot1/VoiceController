#include <chrono>
#include <filesystem>

#include "platform/process.h"
#include "test.h"
#include "tools/plugins.h"
#include "util.h"

using namespace vc;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Points the plugin loader at a fresh temp dir for the lifetime of the object.
struct TempTools {
    fs::path dir;
    TempTools() {
        dir = fs::temp_directory_path() / ("vc_plugin_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        plugins::set_tools_dir_for_tests(dir);
    }
    ~TempTools() {
        plugins::set_tools_dir_for_tests({});
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

json base_manifest() {
    return json::parse(R"({
      "name": "demo_tool", "description": "Does a demo.",
      "parameters": {"type":"object","properties":{"name":{"type":"string","description":"n"}},"required":["name"]},
      "run": {"type":"command","command":{"default":["echo","{{name}}"]}}
    })");
}

bool bad(json m, const char* why) {
    std::string err;
    bool ok = plugins::validate(m, &err);
    if (ok) std::printf("  (expected rejection: %s)\n", why);
    return !ok && !err.empty();
}

bool interpreter_available(const char* exe, const char* flag) {
    auto r = platform::run_process({exe, flag});
    return r.started && r.exit_code == 0;
}

// Command that prints "N=<count>" and "[arg]" per argument, without any shell re-parsing the arguments.
json echo_args_command(const fs::path& dir) {
#ifdef _WIN32
    auto script = dir / "args.ps1";
    write_text_file(script, "Write-Output \"N=$($args.Count)\"; foreach ($a in $args) { Write-Output \"[$a]\" }");
    return {{"windows", {"powershell", "-NoProfile", "-NonInteractive", "-File", narrow(script.wstring()), "{{text}}", "tail"}},
            {"default", {"/bin/sh", "-c", "echo N=$#; for a in \"$@\"; do echo \"[$a]\"; done", "sh", "{{text}}", "tail"}}};
#else
    (void)dir;
    return {{"default", {"/bin/sh", "-c", "echo N=$#; for a in \"$@\"; do echo \"[$a]\"; done", "sh", "{{text}}", "tail"}}};
#endif
}

}  // namespace

TEST(plugins_validate_accepts_good_manifest) {
    std::string err;
    CHECK(plugins::validate(base_manifest(), &err));
    auto m = base_manifest();
    m["tier"] = "safe";
    m["version"] = "1";
    m["run"]["timeout_ms"] = 120000;
    m["run"]["max_output"] = 20000;
    CHECK(plugins::validate(m, &err));
    m["run"] = {{"type", "script"}, {"script", {{"language", "python"}, {"source", "print(1)"}}}};
    CHECK(plugins::validate(m, &err));
}

TEST(plugins_validate_rejects_bad_manifests) {
    auto m = base_manifest();
    CHECK(bad(json::array(), "not an object"));
    for (const char* n : {"A", "a", "1abc", "has-dash", "Upper", "this_name_is_way_too_long_for_the_limit_of_forty"}) {
        auto x = m; x["name"] = n;
        CHECK(bad(x, n));
    }
    { auto x = m; x.erase("description"); CHECK(bad(x, "no description")); }
    { auto x = m; x["description"] = ""; CHECK(bad(x, "empty description")); }
    { auto x = m; x["description"] = std::string(401, 'a'); CHECK(bad(x, "long description")); }
    { auto x = m; x["parameters"]["properties"]["name"]["type"] = "array"; CHECK(bad(x, "array type")); }
    { auto x = m; x["parameters"]["properties"]["name"]["type"] = "object"; CHECK(bad(x, "object type")); }
    { auto x = m; x["parameters"]["required"] = {"nope"}; CHECK(bad(x, "required unknown")); }
    { auto x = m; x["parameters"]["type"] = "array"; CHECK(bad(x, "params not object")); }
    {
        auto x = m;
        for (int i = 0; i < 11; ++i) x["parameters"]["properties"]["p" + std::to_string(i)] = {{"type", "string"}};
        CHECK(bad(x, "11 props"));
    }
    { auto x = m; x["tier"] = "root"; CHECK(bad(x, "tier")); }
    { auto x = m; x["run"]["type"] = "shell"; CHECK(bad(x, "run type")); }
    { auto x = m; x["run"]["command"] = {{"beos", {"x"}}}; CHECK(bad(x, "unknown os key")); }
    { auto x = m; x["run"]["command"] = {{"default", "echo hi"}}; CHECK(bad(x, "argv must be array")); }
    { auto x = m; x["run"]["command"] = {{"default", json::array()}}; CHECK(bad(x, "empty argv")); }
    { auto x = m; x["run"]["command"] = {{"default", {"echo", "{{missing}}"}}}; CHECK(bad(x, "unknown placeholder")); }
    { auto x = m; x["run"]["command"] = {{"default", {"{{name}}"}}}; CHECK(bad(x, "placeholder in argv0")); }
    { auto x = m; x["run"]["timeout_ms"] = 0; CHECK(bad(x, "timeout 0")); }
    { auto x = m; x["run"]["timeout_ms"] = 120001; CHECK(bad(x, "timeout too big")); }
    { auto x = m; x["run"]["max_output"] = 20001; CHECK(bad(x, "max_output too big")); }
    { auto x = m; x["run"] = {{"type", "script"}, {"script", {{"language", "ruby"}, {"source", "x"}}}}; CHECK(bad(x, "language")); }
    { auto x = m; x["run"] = {{"type", "script"}, {"script", {{"language", "node"}, {"source", std::string(8001, 'x')}}}}; CHECK(bad(x, "source too long")); }
    { auto x = m; x["run"] = {{"type", "script"}, {"script", {{"language", "node"}, {"source", ""}}}}; CHECK(bad(x, "empty source")); }
}

TEST(plugins_shipped_examples_validate) {
    // examples/tools is resolved relative to the source tree via this file's path.
    fs::path dir = fs::path(__FILE__).parent_path().parent_path() / "examples" / "tools";
    int n = 0;
    for (auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".json") continue;
        std::string text, err;
        CHECK(read_text_file(e.path(), text));
        auto j = json::parse(text, nullptr, false);
        CHECK(!j.is_discarded());
        CHECK(plugins::validate(j, &err));
        if (!err.empty()) std::printf("  %s: %s\n", e.path().filename().string().c_str(), err.c_str());
        ++n;
    }
    CHECK(n >= 3);
}

TEST(plugins_save_list_remove_roundtrip) {
    TempTools tmp;
    std::string err;
    CHECK(plugins::list_manifests().empty());
    CHECK(plugins::save_tool(base_manifest(), &err));
    CHECK(fs::exists(tmp.dir / "demo_tool.json"));
    CHECK(plugins::list_manifests().size() == 1);
    auto bad_m = base_manifest();
    bad_m["name"] = "Bad Name";
    CHECK(!plugins::save_tool(bad_m, &err) && !err.empty());
    CHECK(plugins::remove_tool("demo_tool", &err));
    CHECK(!plugins::remove_tool("demo_tool", &err));
    CHECK(!plugins::remove_tool("../evil", &err));
    CHECK(plugins::list_manifests().empty());
}

TEST(plugins_load_replaces_and_removes_plugin_tools) {
    TempTools tmp;
    tools::Registry reg;
    tools::Tool b;
    b.name = "open_app"; b.description = "builtin"; b.parameters = tools::schema_object(json::object());
    b.run = [](const json&) { return std::string("builtin ran"); };
    reg.add(b);

    std::string err;
    CHECK(plugins::save_tool(base_manifest(), &err));
    auto shadow = base_manifest();
    shadow["name"] = "open_app";
    CHECK(plugins::save_tool(shadow, &err));
    write_text_file(tmp.dir / "broken.json", "{ not json");

    auto rep = plugins::load_into(reg);
    CHECK(rep.loaded.size() == 1 && rep.loaded[0] == "demo_tool");
    CHECK(rep.errors.size() == 2);
    const tools::Tool* t = reg.find("demo_tool");
    CHECK(t && t->source == "plugin" && t->tier == tools::Tier::Confirm && t->run && t->describe);
    CHECK(reg.find("open_app")->source == "builtin");
    CHECK(reg.find("open_app")->run(json::object()) == "builtin ran");
    CHECK(t && t->parameters["properties"].contains("name"));

    // Reload after deleting the file: the plugin tool disappears, the built-in stays.
    CHECK(plugins::remove_tool("demo_tool", &err));
    rep = plugins::load_into(reg);
    CHECK(reg.find("demo_tool") == nullptr);
    CHECK(reg.find("open_app") != nullptr);
}

TEST(plugins_tier_mapping) {
    TempTools tmp;
    std::string err;
    for (auto [name, tier] : {std::pair{"t_safe", "safe"}, {"t_mod", "moderate"}, {"t_conf", "confirm"}}) {
        auto m = base_manifest();
        m["name"] = name; m["tier"] = tier;
        CHECK(plugins::save_tool(m, &err));
    }
    tools::Registry reg;
    plugins::load_into(reg);
    CHECK(reg.find("t_safe")->tier == tools::Tier::Safe);
    CHECK(reg.find("t_mod")->tier == tools::Tier::Moderate);
    CHECK(reg.find("t_conf")->tier == tools::Tier::Confirm);
}

TEST(plugins_os_selection) {
#if defined(_WIN32)
    const char *mine = "windows", *other1 = "macos", *other2 = "linux";
#elif defined(__APPLE__)
    const char *mine = "macos", *other1 = "windows", *other2 = "linux";
#else
    const char *mine = "linux", *other1 = "windows", *other2 = "macos";
#endif
    TempTools tmp;
    std::string err;
    auto none = base_manifest();
    none["name"] = "other_os_only";
    none["run"]["command"] = {{other1, {"x"}}, {other2, {"y"}}};
    auto dflt = base_manifest();
    dflt["name"] = "uses_default";
    dflt["run"]["command"] = {{other1, {"x"}}, {"default", {"echo", "{{name}}"}}};
    auto exact = base_manifest();
    exact["name"] = "uses_exact";
    exact["run"]["command"] = {{mine, {"echo", "{{name}}"}}, {other1, {"x"}}};
    for (auto* m : {&none, &dflt, &exact}) CHECK(plugins::save_tool(*m, &err));
    tools::Registry reg;
    auto rep = plugins::load_into(reg);
    CHECK(reg.find("other_os_only") == nullptr);
    CHECK(reg.find("uses_default") && reg.find("uses_exact"));
    bool reported = false;
    for (auto& [f, why] : rep.errors) if (why.find("not available on this OS") != std::string::npos) reported = true;
    CHECK(reported);
    // describe() shows the exact command line the user is approving.
    std::string d = reg.find("uses_exact")->describe({{"name", "world peace"}});
    CHECK(d.find("echo") != std::string::npos && d.find("\"world peace\"") != std::string::npos);
}

TEST(plugins_hostile_values_remain_single_arguments) {
    TempTools tmp;
    auto m = base_manifest();
    m["name"] = "echo_args";
    m["parameters"] = tools::schema_object({{"text", tools::prop_string("t")}}, {"text"});
    m["run"]["command"] = echo_args_command(tmp.dir);
    m["run"]["timeout_ms"] = 30000;
    std::string err;
    CHECK(plugins::save_tool(m, &err));
    tools::Registry reg;
    plugins::load_into(reg);
    auto* t = reg.find("echo_args");
    CHECK(t != nullptr);
    if (!t) return;
    for (const char* v : {"a b; c & d", "x \"quoted\" | y", "trailing\\", "$(calc) `id` %PATH% > out.txt"}) {
        std::string out = t->run({{"text", v}});
        CHECK(out.find("N=2") != std::string::npos);
        CHECK(out.find(std::string("[") + v + "]") != std::string::npos);
        CHECK(out.find("[tail]") != std::string::npos);
    }
    CHECK(t->run(json::object()).find("missing required parameter") != std::string::npos);
    // describe shows the substituted command
    CHECK(t->describe({{"text", "a b"}}).find("a b") != std::string::npos);
}

TEST(plugins_command_nonzero_exit_and_missing_program) {
    TempTools tmp;
    std::string err;
    auto m = base_manifest();
    m["name"] = "no_such_prog";
    m["run"]["command"] = {{"default", {"vc_definitely_not_a_real_program_xyz", "{{name}}"}}};
    CHECK(plugins::save_tool(m, &err));
    tools::Registry reg;
    plugins::load_into(reg);
    std::string out = reg.find("no_such_prog")->run({{"name", "x"}});
    CHECK(out.rfind("Error:", 0) == 0);
}

TEST(plugins_script_tool_python) {
    if (!interpreter_available("python", "--version") && !interpreter_available("python3", "--version")) {
        std::printf("  (python not found, skipping)\n");
        return;
    }
    TempTools tmp;
    std::string err;
    auto m = base_manifest();
    m["name"] = "py_tool";
    m["parameters"] = tools::schema_object({{"who", tools::prop_string("w")}, {"n", tools::prop_int("n")}}, {"who"});
    m["run"] = {{"type", "script"}, {"timeout_ms", 30000},
                {"script", {{"language", "python"},
                            {"source", "import json,os,sys\na=json.load(sys.stdin)\nprint('stdin:'+a['who']+':'+str(a['n']))\nprint('env:'+os.environ['VC_ARG_WHO']+':'+os.environ['VC_ARG_N'])\nsys.exit(0)\n"}}}};
    CHECK(plugins::save_tool(m, &err));
    tools::Registry reg;
    plugins::load_into(reg);
    auto* t = reg.find("py_tool");
    CHECK(t != nullptr);
    if (!t) return;
    std::string out = t->run({{"who", "a b; c & d"}, {"n", 7}});
    CHECK(out.find("stdin:a b; c & d:7") != std::string::npos);
    CHECK(out.find("env:a b; c & d:7") != std::string::npos);
    CHECK(t->describe({{"who", "x"}}).find("import json") != std::string::npos);
    // temp script files are cleaned up
    int leftovers = 0;
    for (auto& e : fs::directory_iterator(fs::temp_directory_path()))
        if (e.path().filename().string().rfind("vc_plugin_", 0) == 0 && e.path().extension() == ".py") ++leftovers;
    CHECK(leftovers == 0);

    // non-zero exit is reported
    auto f = m;
    f["name"] = "py_fail";
    f["run"]["script"]["source"] = "import sys\nprint('boom')\nsys.exit(5)\n";
    CHECK(plugins::save_tool(f, &err));
    plugins::load_into(reg);
    std::string fo = reg.find("py_fail")->run({{"who", "x"}});
    CHECK(fo.find("boom") != std::string::npos && fo.find("exit code 5") != std::string::npos);
}

TEST(plugins_timeout_is_reported) {
    TempTools tmp;
    std::string err;
    auto m = base_manifest();
    m["name"] = "sleeper";
    m["parameters"] = tools::schema_object(json::object());
#ifdef _WIN32
    m["run"]["command"] = {{"default", {"powershell", "-NoProfile", "-NonInteractive", "-Command", "Start-Sleep -Seconds 30"}}};
#else
    m["run"]["command"] = {{"default", {"/bin/sh", "-c", "sleep 30"}}};
#endif
    m["run"]["timeout_ms"] = 700;
    CHECK(plugins::save_tool(m, &err));
    tools::Registry reg;
    plugins::load_into(reg);
    std::string out = reg.find("sleeper")->run(json::object());
    CHECK(out.find("Timed out") != std::string::npos);
}
