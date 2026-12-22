#pragma once
// MCP servers from <app data>/mcp.json ("mcpServers", as in Claude Desktop): connects them in the background and
// registers their tools (source "mcp", names mcp__<server>__<tool>). See docs/MCP.md.
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "tools/mcp_client.h"
#include "tools/registry.h"

namespace vc::mcp {

std::filesystem::path config_path();
void set_config_path_for_tests(const std::filesystem::path& p);  // empty restores the default

// Reads the "mcpServers" object. Entries that cannot be used are skipped and explained in `errors`.
std::vector<ServerConfig> parse_config(const nlohmann::json& j, std::vector<std::string>* errors);
// Registry name for a server's tool: only [A-Za-z0-9_-], at most 64 characters (what the model APIs accept).
std::string tool_name(const std::string& server, const std::string& tool);

struct ServerStatus {
    std::string name;
    std::string state;    // "connecting", "ready", "error", "disabled"
    std::string message;  // why, when state is "error"
    size_t tools = 0;
};

struct Snapshot {
    std::vector<ServerStatus> servers;
    std::vector<tools::ToolInfo> tools;
    std::vector<std::string> config_errors;
};
// Live state of the app's manager (empty when there is none). For the Tools page.
Snapshot snapshot();

class Manager {
public:
    explicit Manager(tools::Registry& registry);
    ~Manager();  // stop()
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    // (Re)reads the config and returns at once. Servers that are unchanged and working are left running.
    void reload();
    // Waits until no server is still connecting. False on timeout.
    bool wait_settled(int timeout_ms);
    void stop();  // kills the server processes and removes their tools
    Snapshot state() const;

private:
    struct Core;
    std::shared_ptr<Core> core_;
};

}  // namespace vc::mcp
