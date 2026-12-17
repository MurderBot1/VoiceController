// create_tool / delete_tool: let the assistant add or remove plugin tools (JSON manifests, see docs/PLUGIN_TOOLS.md).
// Only offered while the built-in "Create tool" skill is enabled.
#include "agent/skills.h"
#include "tools/builtin.h"
#include "tools/plugins.h"
#include "util.h"

namespace vc::tools {
namespace {
constexpr const char* kCreateToolSkillId = "create_tool";

bool skill_on() { return skills::is_enabled(kCreateToolSkillId); }

std::string clip(const std::string& s, size_t max) { return s.size() <= max ? s : s.substr(0, max) + "..."; }

// Parses the manifest text; on success forces the safe tier and drops any trusted flag.
bool parse_manifest(const json& a, json& out, std::string* err) {
    if (!a.contains("manifest") || !a["manifest"].is_string()) { *err = "The 'manifest' argument must be a JSON string."; return false; }
    out = json::parse(a["manifest"].get<std::string>(), nullptr, false);
    if (out.is_discarded() || !out.is_object()) { *err = "The manifest is not valid JSON (it must be a single JSON object)."; return false; }
    out["tier"] = "confirm";
    out.erase("trusted");
    return true;
}

std::string argv_text(const json& v) {
    std::string s;
    if (!v.is_array()) return s;
    for (auto& e : v) { if (!s.empty()) s += ' '; s += e.is_string() ? e.get<std::string>() : e.dump(); }
    return s;
}

std::string describe_manifest(const json& a) {
    json m; std::string err;
    if (!parse_manifest(a, m, &err)) return "Create a tool (invalid manifest: " + err + ")";
    std::string out = "Create tool '" + m.value("name", std::string("?")) + "': " + clip(m.value("description", std::string()), 200) + "\n";
    std::string body;
    if (m.contains("run") && m["run"].is_object()) {
        const json& run = m["run"];
        if (run.value("type", "") == "script" && run.contains("script") && run["script"].is_object()) {
            body = "Script (" + run["script"].value("language", std::string("?")) + "):\n" + run["script"].value("source", std::string());
        } else if (run.contains("command") && run["command"].is_object()) {
            for (auto& [os, argv] : run["command"].items()) body += os + ": " + argv_text(argv) + "\n";
        }
    }
    return out + clip(body, 600);
}
}  // namespace

void register_create_tool(Registry& r) {
    Registry* reg = &r;
    {
        Tool t;
        t.name = "create_tool";
        t.description =
            "Create a new plugin tool for the assistant from a JSON manifest (see the 'Create tool' skill for the format). "
            "The user must approve it. The tool is available immediately afterwards.";
        t.parameters = schema_object({{"manifest", prop_string("The complete tool manifest as JSON text")}}, {"manifest"});
        t.tier = Tier::Confirm;
        t.available = skill_on;
        t.describe = describe_manifest;
        t.run = [reg](const json& a) -> std::string {
            json m; std::string err;
            if (!parse_manifest(a, m, &err)) return "Error: " + err;
            if (!plugins::validate(m, &err)) return "Error: " + err;
            if (!plugins::save_tool(m, &err)) return "Error: " + err;
            plugins::load_into(*reg);
            return "Created tool '" + m.value("name", std::string()) + "'. It is available now and asks for confirmation before each use.";
        };
        r.add(std::move(t));
    }
    {
        Tool t;
        t.name = "delete_tool";
        t.description = "Delete a plugin tool that was created earlier (built-in tools cannot be deleted).";
        t.parameters = schema_object({{"name", prop_string("Name of the plugin tool to delete")}}, {"name"});
        t.tier = Tier::Confirm;
        t.available = skill_on;
        t.describe = [](const json& a) { return "Delete plugin tool '" + a.value("name", std::string("?")) + "'"; };
        t.run = [reg](const json& a) -> std::string {
            std::string name = a.value("name", std::string());
            const Tool* existing = reg->find(name);
            if (!existing) return "Error: no tool named '" + name + "'.";
            if (existing->source != "plugin") return "Error: '" + name + "' is a built-in tool and cannot be deleted.";
            std::string err;
            if (!plugins::remove_tool(name, &err)) return "Error: " + err;
            plugins::load_into(*reg);
            return "Deleted tool '" + name + "'.";
        };
        r.add(std::move(t));
    }
}

}  // namespace vc::tools
