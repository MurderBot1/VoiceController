#pragma once
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "agent/types.h"

namespace vc::tools {
using nlohmann::json;

// safe: runs immediately. moderate: runs immediately, HUD shows it. confirm: user must approve first.
enum class Tier { Safe, Moderate, Confirm };

struct Tool {
    std::string name;
    std::string description;
    json parameters;  // JSON Schema (type=object)
    Tier tier = Tier::Safe;
    std::function<std::string(const json& args)> run;  // returns a short human/LLM readable result
    // Optional: human description of what this call will do, shown in the confirmation prompt.
    std::function<std::string(const json& args)> describe;
    // Optional: for confirm-tier tools, return true to skip the prompt for this particular call (e.g. read-only commands).
    std::function<bool(const json& args)> auto_approve;
    // Optional: when set and returning false the tool is hidden from the model (e.g. its skill is switched off).
    std::function<bool()> available;
    // "builtin" (compiled in), "plugin" (JSON manifest) or "mcp" (MCP server); the last two are replaced on reload.
    std::string source = "builtin";
    // Optional: used instead of `run` when the model may receive pictures (see Agent::run); `run` is the text-only result.
    std::function<std::string(const json& args, std::vector<agent::Image>& images)> run_with_images;
    bool private_result = false;  // the result shows the user's screen: kept out of logs and history
};

// Read-only description of a registered tool (for the Settings > Skills > Tools view).
struct ToolInfo {
    std::string name, description, source;  // source: "builtin" | "plugin" | "mcp"
    json parameters;
    Tier tier = Tier::Safe;
    bool available = true;  // false while the tool's skill is switched off
};

class Registry {
public:
    void add(Tool t);
    const Tool* find(const std::string& name) const;
    // Removes every tool whose `source` matches (used to reload plugin tools). Returns how many were removed.
    size_t remove_source(const std::string& source);
    std::vector<agent::ToolSpec> specs() const;
    size_t size() const;
    std::vector<ToolInfo> list() const;  // every tool (including currently unavailable ones), registration order
private:
    // Thread-safe: conversations run on different threads and a plugin reload can happen while a tool is running.
    // Tools are heap-allocated and never freed while the registry lives (replaced/removed ones move to retired_), so a
    // `const Tool*` returned by find() stays valid for the duration of a call.
    mutable std::shared_ptr<std::mutex> mu_ = std::make_shared<std::mutex>();
    std::vector<std::shared_ptr<Tool>> tools_;
    std::vector<std::shared_ptr<Tool>> retired_;
};

// Schema helpers
json schema_object(const json& properties, const std::vector<std::string>& required = {});
json prop_string(const std::string& description);
json prop_int(const std::string& description);
json prop_enum(const std::string& description, const std::vector<std::string>& values);

std::string summarize_call(const std::string& name, const json& args);  // e.g. set_volume(level=30)
void register_builtin_tools(Registry& r);

}  // namespace vc::tools
