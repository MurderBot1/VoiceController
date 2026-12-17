#pragma once
#include <functional>
#include <map>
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
    // "builtin" (compiled in) or "plugin" (loaded from a JSON manifest; replaced on reload).
    std::string source = "builtin";
};

class Registry {
public:
    void add(Tool t);
    const Tool* find(const std::string& name) const;
    // Removes every tool whose `source` matches (used to reload plugin tools). Returns how many were removed.
    size_t remove_source(const std::string& source);
    std::vector<agent::ToolSpec> specs() const;
    size_t size() const { return tools_.size(); }
private:
    std::vector<Tool> tools_;
};

// Schema helpers
json schema_object(const json& properties, const std::vector<std::string>& required = {});
json prop_string(const std::string& description);
json prop_int(const std::string& description);
json prop_enum(const std::string& description, const std::vector<std::string>& values);

std::string summarize_call(const std::string& name, const json& args);  // e.g. set_volume(level=30)
void register_builtin_tools(Registry& r);

}  // namespace vc::tools
