#pragma once
// Model Context Protocol client for one server: stdio and Streamable HTTP transports.
// Speaks the current stateless revision (2026-07-28: server/discover, per-request _meta) and falls back to the
// initialize handshake of 2025-11-25 and earlier, which most published servers still use.
#include <atomic>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "net/http.h"

namespace vc::mcp {

struct ServerConfig {
    std::string name;
    std::string command;  // stdio
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;
    std::string cwd;
    std::string url;  // Streamable HTTP
    std::vector<std::pair<std::string, std::string>> headers;
    bool disabled = false;
    std::string tier = "confirm";  // safe | moderate | confirm
    int timeout_ms = 60000;          // one tool call
    int startup_timeout_ms = 60000;  // connecting (npx/uvx may download a package first)
    int probe_timeout_ms = 5000;     // stdio: how long to wait for server/discover before also trying initialize
    std::string fingerprint;         // changes whenever the configuration does
};

struct RemoteTool {
    std::string name, description;
    nlohmann::json input_schema = nlohmann::json::object();
    // x-mcp-header parameters (HTTP only): header name part -> path of property names inside the arguments.
    std::vector<std::pair<std::string, std::vector<std::string>>> header_params;
};

using HttpFn = std::function<HttpResponse(const HttpRequest&, const DataCallback&)>;

class Client {
public:
    // `cancel` aborts any wait. `http` replaces the real HTTP stack in tests.
    Client(ServerConfig cfg, const std::atomic<bool>* cancel = nullptr, HttpFn http = {});
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Starts the transport, negotiates the protocol and lists the tools. Not thread-safe (neither is call()).
    bool connect(std::string* error);
    const std::vector<RemoteTool>& tools() const;
    // Runs one tool. Returns the text for the model; errors start with "Error".
    std::string call(const std::string& tool, const nlohmann::json& args);
    bool alive();  // false once a stdio server has exited
    std::string protocol_version() const;
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// ---- pieces exposed for tests -----------------------------------------------------------------------------------
// Feeds Server-Sent Events text; calls `on_event` with each event's data. Returns false once on_event did.
class SseParser {
public:
    bool feed(const char* p, size_t n, const std::function<bool(const std::string&)>& on_event);
    bool finish(const std::function<bool(const std::string&)>& on_event);  // stream ended without a blank line

private:
    bool line(const std::function<bool(const std::string&)>& on_event);
    std::string line_, data_;
    bool has_data_ = false;
};

std::string base64(const std::string& s);
std::string header_value(const std::string& s);  // as-is, or =?base64?..?= when not safe in a header
// Validates x-mcp-header annotations and collects them. False means the tool definition must be rejected.
bool header_annotations(const nlohmann::json& schema, std::vector<std::pair<std::string, std::vector<std::string>>>* out,
                        std::string* why);
// Text for the model from a CallToolResult.
std::string result_text(const nlohmann::json& result);

}  // namespace vc::mcp
