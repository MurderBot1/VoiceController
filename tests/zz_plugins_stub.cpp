// TEMPORARY STUB - integrator deletes this file when merging the real plugins.cpp
// In-memory implementation of tools/plugins.h so create_tool tests can link and run.
#include <map>

#include "tools/plugins.h"

namespace vc::plugins {
namespace {
std::map<std::string, nlohmann::json>& store() { static std::map<std::string, nlohmann::json> m; return m; }
}  // namespace

std::filesystem::path tools_dir() { return std::filesystem::temp_directory_path() / "vc_stub_tools"; }

bool validate(const nlohmann::json& m, std::string* err) {
    auto fail = [&](const char* s) { if (err) *err = s; return false; };
    if (!m.is_object()) return fail("manifest must be an object");
    std::string n = m.value("name", "");
    if (n.size() < 2 || n.size() > 40 || !(n[0] >= 'a' && n[0] <= 'z')) return fail("invalid name");
    if (m.value("description", "").empty()) return fail("description required");
    if (!m.contains("parameters") || !m["parameters"].is_object()) return fail("parameters required");
    if (!m.contains("run") || !m["run"].is_object()) return fail("run required");
    return true;
}
bool save_tool(const nlohmann::json& m, std::string* err) {
    if (!validate(m, err)) return false;
    store()[m["name"].get<std::string>()] = m;
    return true;
}
bool remove_tool(const std::string& name, std::string* err) {
    if (!store().erase(name)) { if (err) *err = "no such plugin tool"; return false; }
    return true;
}
std::vector<nlohmann::json> list_manifests() {
    std::vector<nlohmann::json> v;
    for (auto& [k, m] : store()) v.push_back(m);
    return v;
}
LoadReport load_into(tools::Registry& reg) {
    LoadReport rep;
    reg.remove_source("plugin");
    for (auto& m : list_manifests()) {
        std::string name = m["name"].get<std::string>();
        if (reg.find(name)) { rep.errors.push_back({name, "name clashes with a built-in tool"}); continue; }
        tools::Tool t;
        t.name = name;
        t.description = m["description"];
        t.parameters = m["parameters"];
        t.tier = tools::Tier::Confirm;
        t.source = "plugin";
        t.run = [](const nlohmann::json&) { return std::string("stub"); };
        reg.add(std::move(t));
        rep.loaded.push_back(name);
    }
    return rep;
}
}  // namespace vc::plugins
