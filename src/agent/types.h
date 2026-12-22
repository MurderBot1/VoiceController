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

// A picture attached to a message (screen captures). Kept in memory only: never written to history or logs.
struct Image {
    std::string mime;      // "image/png" | "image/jpeg"
    std::string data_b64;  // base64, no line breaks
};

struct Message {
    enum class Role { System, User, Assistant, Tool };
    Role role = Role::User;
    std::string content;
    std::vector<ToolCall> tool_calls;  // Assistant only
    std::string tool_call_id;          // Tool only
    std::string tool_name;             // Tool only
    std::vector<Image> images;         // User or Tool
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
    // False when the current model is known to be text-only (unknown = true; a rejected request is retried without).
    virtual bool supports_vision() { return true; }
    // True only when a picture sent to this provider stays on this PC.
    virtual bool images_stay_local() { return false; }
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
// `model` picks the image layout: Gemini 3 takes pictures inside the functionResponse.
json build_request(const std::vector<Message>&, const std::vector<ToolSpec>&, const std::string& model = {});
ChatResult parse_response(const json&);
}

std::string error_message_from_body(const std::string& body, int status);
bool is_loopback_url(const std::string& url);              // localhost / 127.x / [::1]
bool is_ollama_cloud_model(const std::string& model);      // "-cloud" / ":cloud" tags run on ollama.com

// Creates the provider selected in `cfg`. `api_key` may be empty for local providers.
std::unique_ptr<Provider> make_provider(const std::string& provider_id, const std::string& base_url,
                                        const std::string& model, const std::string& api_key);

}  // namespace vc::agent
