#pragma once
#include <atomic>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "app/config.h"

namespace vc::agent {
using json = nlohmann::json;

struct ToolCall {
    std::string id;
    std::string name;
    json args = json::object();
    json extra;  // provider-specific data that must round-trip (e.g. Gemini thoughtSignature)
};

struct Message {
    enum class Role { System, User, Assistant, Tool };
    Role role = Role::User;
    std::string content;
    std::vector<ToolCall> tool_calls;  // Assistant only
    std::string tool_call_id;          // Tool only
    std::string tool_name;             // Tool only
};

struct ToolSpec {
    std::string name;
    std::string description;
    json parameters;  // JSON Schema object
};

struct ChatResult {
    bool ok = false;
    std::string text;
    std::vector<ToolCall> tool_calls;
    std::string error;
    int http_status = 0;
    bool rate_limited = false;
};

struct TestResult {
    bool ok = false;
    std::string message;
    std::vector<std::string> models;
};

class Provider {
public:
    virtual ~Provider() = default;
    virtual std::string id() const = 0;
    virtual ChatResult chat(const std::vector<Message>& messages, const std::vector<ToolSpec>& tools,
                            const std::atomic<bool>* cancel) = 0;
    virtual TestResult test() = 0;
};

// Pure request-building / response-parsing functions (unit tested without network access).
namespace ollama {
json build_request(const std::string& model, const std::vector<Message>&, const std::vector<ToolSpec>&);
ChatResult parse_response(const json&);
}
namespace openai {
json build_request(const std::string& model, const std::vector<Message>&, const std::vector<ToolSpec>&);
ChatResult parse_response(const json&);
}
namespace anthropic {
json build_request(const std::string& model, const std::vector<Message>&, const std::vector<ToolSpec>&);
ChatResult parse_response(const json&);
}
namespace gemini {
json build_request(const std::vector<Message>&, const std::vector<ToolSpec>&);
ChatResult parse_response(const json&);
}

std::string error_message_from_body(const std::string& body, int status);

// Creates the provider selected in `cfg`. `api_key` may be empty for local providers.
std::unique_ptr<Provider> make_provider(const std::string& provider_id, const std::string& base_url,
                                        const std::string& model, const std::string& api_key);

}  // namespace vc::agent
