#pragma once
// Picks which tool definitions go to the model for one request. Sending every tool makes requests large enough to
// overflow a small local model's context. Matching is local (keywords only); the model can ask for more with
// `load_tools`. This only changes what is advertised: tiers and confirmations are applied as before (tools/invoke).
#include <set>
#include <string>
#include <vector>

#include "agent/types.h"

namespace vc::tools {

inline constexpr const char* kLoadTools = "load_tools";

// Group of a tool name: "audio", "files", ..., "mcp:<server>". Empty = not grouped, always offered (common actions,
// plugin tools and anything this table does not know).
std::string group_of(const std::string& tool_name);

// Groups a spoken request points at. `foreground_process` helps with "this page" style requests.
std::set<std::string> match_groups(const std::string& text, const std::string& foreground_process = {});

class Selector {
public:
    // `all`: every tool that could be offered. With `enabled` false, everything is always offered.
    Selector(std::vector<agent::ToolSpec> all, bool enabled);
    // Adds what the request needs. `skills_text` is the enabled skills / routines part of the system prompt.
    void add_request(const std::string& text, const std::string& foreground_process, const std::string& skills_text = {});
    void add_group(const std::string& group) { groups_.insert(group); }
    void add_tool(const std::string& name);  // offers the tool's group
    // The definitions to send now, in registry order, plus load_tools when something is left out.
    std::vector<agent::ToolSpec> offered() const;
    bool hiding() const;  // true if some tool is currently left out
    // Handles a load_tools call and returns the result text for the model.
    std::string load(const agent::json& args);
    // True for the name of a group that has tools. Small models often call the group as if it were a tool.
    bool is_group(const std::string& name) const;

private:
    bool is_offered(const agent::ToolSpec& t) const;
    std::set<std::string> hidden_groups() const;
    std::vector<agent::ToolSpec> all_;
    std::set<std::string> groups_, names_;
    bool enabled_;
};

}  // namespace vc::tools
