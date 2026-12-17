#include <filesystem>

#include "agent/skills.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/plugins.h"
#include "tools/registry.h"

using namespace vc;
namespace fs = std::filesystem;
using vc::tools::json;

namespace {
struct TempSkills {
    fs::path path = fs::temp_directory_path() / "vc_test_create_tool_skills.json";
    fs::path tools_dir = fs::temp_directory_path() / "vc_test_create_tool_tools";  // never touch the real tools folder
    TempSkills() {
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove_all(tools_dir, ec);
        skills::set_storage_path_for_tests(path);
        plugins::set_tools_dir_for_tests(tools_dir);
    }
    ~TempSkills() {
        skills::set_storage_path_for_tests({});
        plugins::set_tools_dir_for_tests({});
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove_all(tools_dir, ec);
    }
};

std::string good_manifest(const std::string& name = "say_hi") {
    json m = {{"name", name},
              {"description", "Print a greeting."},
              {"parameters", {{"type", "object"}, {"properties", {{"who", {{"type", "string"}}}}}, {"required", json::array({"who"})}}},
              {"tier", "safe"},
              {"trusted", true},
              {"run", {{"type", "command"}, {"command", {{"windows", json::array({"cmd", "/c", "echo", "{{who}}"})}, {"default", json::array({"echo", "{{who}}"})}}}}}};
    return m.dump();
}
}  // namespace

TEST(create_tool_rejects_invalid_json_and_failed_validation) {
    TempSkills ts;
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    auto* t = reg.find("create_tool");
    CHECK(t != nullptr);
    if (!t) return;
    CHECK(t->run({{"manifest", "{not json"}}).find("Error") == 0);
    CHECK(t->run({{"manifest", "[1,2]"}}).find("Error") == 0);
    CHECK(t->run(json::object()).find("Error") == 0);
    CHECK(t->run({{"manifest", R"({"name":"X","description":"d"})"}}).find("Error") == 0);
    CHECK(plugins::list_manifests().empty() || reg.find("X") == nullptr);
}

TEST(create_tool_forces_confirm_tier_and_registers_immediately) {
    TempSkills ts;
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    auto* t = reg.find("create_tool");
    CHECK(t && t->tier == tools::Tier::Confirm && t->describe);
    if (!t) return;
    CHECK(reg.find("say_hi") == nullptr);
    auto r = t->run({{"manifest", good_manifest()}});
    CHECK(r.find("Created tool 'say_hi'") == 0);
    auto* made = reg.find("say_hi");
    CHECK(made != nullptr && made->source == "plugin");
    bool saved_confirm = false, no_trusted = false;
    for (auto& m : plugins::list_manifests())
        if (m["name"] == "say_hi") { saved_confirm = m["tier"] == "confirm"; no_trusted = !m.contains("trusted"); }
    CHECK(saved_confirm && no_trusted);

    auto d = t->describe({{"manifest", good_manifest("other_tool")}});
    CHECK(d.find("other_tool") != std::string::npos && d.find("Print a greeting.") != std::string::npos);
    CHECK(d.find("echo") != std::string::npos);

    reg.find("delete_tool")->run({{"name", "say_hi"}});
}

TEST(create_tool_and_delete_tool_are_gated_by_the_skill) {
    TempSkills ts;
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    CHECK(reg.find("create_tool") && reg.find("delete_tool"));
    skills::set_enabled("create_tool", false);
    CHECK(reg.find("create_tool") == nullptr && reg.find("delete_tool") == nullptr);
    for (auto& sp : reg.specs()) CHECK(sp.name != "create_tool" && sp.name != "delete_tool");
    skills::set_enabled("create_tool", true);
    CHECK(reg.find("create_tool") != nullptr);
}

TEST(delete_tool_only_removes_plugin_tools) {
    TempSkills ts;
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    auto* c = reg.find("create_tool");
    auto* d = reg.find("delete_tool");
    CHECK(c && d && d->tier == tools::Tier::Confirm);
    if (!c || !d) return;
    CHECK(c->run({{"manifest", good_manifest("temp_tool")}}).find("Created") == 0);
    CHECK(d->run({{"name", "create_skill"}}).find("Error") == 0);
    CHECK(reg.find("create_skill") != nullptr);
    CHECK(d->run({{"name", "does_not_exist"}}).find("Error") == 0);
    CHECK(d->run({{"name", "temp_tool"}}).find("Deleted") == 0);
    CHECK(reg.find("temp_tool") == nullptr);
}
