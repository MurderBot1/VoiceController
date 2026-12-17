// Request building / response parsing for the four wire formats.
#include <sstream>

#include "agent/types.h"

namespace vc::agent {

using Role = Message::Role;

static json parse_args_string(const std::string& s) {
    if (s.empty()) return json::object();
    json j = json::parse(s, nullptr, false);
    return j.is_object() ? j : json::object();
}

std::string error_message_from_body(const std::string& body, int status) {
    json j = json::parse(body, nullptr, false);
    std::string msg;
    if (j.is_object()) {
        if (j.contains("error")) {
            auto& e = j["error"];
            if (e.is_string()) msg = e.get<std::string>();
            else if (e.is_object() && e.contains("message") && e["message"].is_string()) msg = e["message"].get<std::string>();
        } else if (j.contains("message") && j["message"].is_string()) {
            msg = j["message"].get<std::string>();
        }
    }
    if (msg.empty()) msg = body.substr(0, 200);
    return "HTTP " + std::to_string(status) + (msg.empty() ? "" : ": " + msg);
}

// ---------------------------------------------------------------- Ollama
namespace ollama {
json build_request(const std::string& model, const std::vector<Message>& msgs, const std::vector<ToolSpec>& tools) {
    json j;
    j["model"] = model;
    j["stream"] = false;
    j["think"] = false;  // snappy voice replies; thinking models otherwise spend seconds reasoning
    j["messages"] = json::array();
    for (auto& m : msgs) {
        json o;
        switch (m.role) {
        case Role::System: o = {{"role", "system"}, {"content", m.content}}; break;
        case Role::User: o = {{"role", "user"}, {"content", m.content}}; break;
        case Role::Assistant:
            o = {{"role", "assistant"}, {"content", m.content}};
            if (!m.tool_calls.empty()) {
                o["tool_calls"] = json::array();
                for (auto& c : m.tool_calls) o["tool_calls"].push_back({{"function", {{"name", c.name}, {"arguments", c.args}}}});
            }
            break;
        case Role::Tool: o = {{"role", "tool"}, {"tool_name", m.tool_name}, {"content", m.content}}; break;
        }
        j["messages"].push_back(o);
    }
    if (!tools.empty()) {
        j["tools"] = json::array();
        for (auto& t : tools)
            j["tools"].push_back({{"type", "function"},
                                  {"function", {{"name", t.name}, {"description", t.description}, {"parameters", t.parameters}}}});
    }
    return j;
}

ChatResult parse_response(const json& j) {
    ChatResult r;
    if (!j.is_object() || !j.contains("message")) { r.error = "unexpected response from Ollama"; return r; }
    auto& m = j["message"];
    if (m.contains("content") && m["content"].is_string()) r.text = m["content"].get<std::string>();
    if (m.contains("tool_calls") && m["tool_calls"].is_array()) {
        int i = 0;
        for (auto& c : m["tool_calls"]) {
            if (!c.contains("function")) continue;
            auto& f = c["function"];
            ToolCall tc;
            tc.id = "call_" + std::to_string(i++);
            tc.name = f.value("name", "");
            if (f.contains("arguments")) tc.args = f["arguments"].is_string() ? parse_args_string(f["arguments"].get<std::string>()) : f["arguments"];
            if (!tc.args.is_object()) tc.args = json::object();
            r.tool_calls.push_back(std::move(tc));
        }
    }
    r.ok = true;
    return r;
}
}  // namespace ollama

// ---------------------------------------------------------------- OpenAI-compatible
namespace openai {
json build_request(const std::string& model, const std::vector<Message>& msgs, const std::vector<ToolSpec>& tools) {
    json j;
    j["model"] = model;
    j["messages"] = json::array();
    for (auto& m : msgs) {
        json o;
        switch (m.role) {
        case Role::System: o = {{"role", "system"}, {"content", m.content}}; break;
        case Role::User: o = {{"role", "user"}, {"content", m.content}}; break;
        case Role::Assistant:
            o = {{"role", "assistant"}};
            o["content"] = m.content.empty() && !m.tool_calls.empty() ? json(nullptr) : json(m.content);
            if (!m.tool_calls.empty()) {
                o["tool_calls"] = json::array();
                for (auto& c : m.tool_calls)
                    o["tool_calls"].push_back({{"id", c.id}, {"type", "function"},
                                               {"function", {{"name", c.name}, {"arguments", c.args.dump()}}}});
            }
            break;
        case Role::Tool: o = {{"role", "tool"}, {"tool_call_id", m.tool_call_id}, {"content", m.content}}; break;
        }
        j["messages"].push_back(o);
    }
    if (!tools.empty()) {
        j["tools"] = json::array();
        for (auto& t : tools)
            j["tools"].push_back({{"type", "function"},
                                  {"function", {{"name", t.name}, {"description", t.description}, {"parameters", t.parameters}}}});
        j["tool_choice"] = "auto";
    }
    return j;
}

ChatResult parse_response(const json& j) {
    ChatResult r;
    if (!j.is_object() || !j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) {
        r.error = "unexpected response (no choices)";
        return r;
    }
    auto& m = j["choices"][0]["message"];
    if (m.contains("content") && m["content"].is_string()) r.text = m["content"].get<std::string>();
    if (m.contains("tool_calls") && m["tool_calls"].is_array()) {
        for (auto& c : m["tool_calls"]) {
            if (!c.contains("function")) continue;
            ToolCall tc;
            tc.id = c.value("id", "call_" + std::to_string(r.tool_calls.size()));
            tc.name = c["function"].value("name", "");
            auto& a = c["function"]["arguments"];
            tc.args = a.is_string() ? parse_args_string(a.get<std::string>()) : (a.is_object() ? a : json::object());
            r.tool_calls.push_back(std::move(tc));
        }
    }
    r.ok = true;
    return r;
}
}  // namespace openai

// ---------------------------------------------------------------- Anthropic
namespace anthropic {
json build_request(const std::string& model, const std::vector<Message>& msgs, const std::vector<ToolSpec>& tools) {
    json j;
    j["model"] = model;
    j["max_tokens"] = 1024;
    std::string system;
    j["messages"] = json::array();
    for (auto& m : msgs) {
        switch (m.role) {
        case Role::System: system += (system.empty() ? "" : "\n\n") + m.content; break;
        case Role::User: j["messages"].push_back({{"role", "user"}, {"content", m.content}}); break;
        case Role::Assistant: {
            json blocks = json::array();
            if (!m.content.empty()) blocks.push_back({{"type", "text"}, {"text", m.content}});
            for (auto& c : m.tool_calls) blocks.push_back({{"type", "tool_use"}, {"id", c.id}, {"name", c.name}, {"input", c.args}});
            if (blocks.empty()) blocks.push_back({{"type", "text"}, {"text", "(no response)"}});
            j["messages"].push_back({{"role", "assistant"}, {"content", blocks}});
            break;
        }
        case Role::Tool: {
            json block = {{"type", "tool_result"}, {"tool_use_id", m.tool_call_id}, {"content", m.content}};
            auto& arr = j["messages"];
            // All results for one assistant turn go into a single user message.
            if (!arr.empty() && arr.back()["role"] == "user" && arr.back()["content"].is_array() &&
                !arr.back()["content"].empty() && arr.back()["content"][0].value("type", "") == "tool_result")
                arr.back()["content"].push_back(block);
            else
                arr.push_back({{"role", "user"}, {"content", json::array({block})}});
            break;
        }
        }
    }
    if (!system.empty()) j["system"] = system;
    if (!tools.empty()) {
        j["tools"] = json::array();
        for (auto& t : tools) j["tools"].push_back({{"name", t.name}, {"description", t.description}, {"input_schema", t.parameters}});
    }
    return j;
}

ChatResult parse_response(const json& j) {
    ChatResult r;
    if (!j.is_object() || !j.contains("content") || !j["content"].is_array()) { r.error = "unexpected response from Anthropic"; return r; }
    for (auto& b : j["content"]) {
        std::string type = b.value("type", "");
        if (type == "text") r.text += b.value("text", "");
        else if (type == "tool_use") {
            ToolCall tc;
            tc.id = b.value("id", "");
            tc.name = b.value("name", "");
            tc.args = b.contains("input") && b["input"].is_object() ? b["input"] : json::object();
            r.tool_calls.push_back(std::move(tc));
        }
    }
    r.ok = true;
    return r;
}
}  // namespace anthropic

// ---------------------------------------------------------------- Gemini
namespace gemini {
// Gemini accepts an OpenAPI subset: drop keys it rejects.
static json clean_schema(const json& s) {
    if (s.is_object()) {
        json o = json::object();
        for (auto it = s.begin(); it != s.end(); ++it) {
            if (it.key() == "additionalProperties" || it.key() == "$schema" || it.key() == "default") continue;
            o[it.key()] = clean_schema(it.value());
        }
        return o;
    }
    if (s.is_array()) {
        json a = json::array();
        for (auto& e : s) a.push_back(clean_schema(e));
        return a;
    }
    return s;
}

json build_request(const std::vector<Message>& msgs, const std::vector<ToolSpec>& tools) {
    json j;
    j["contents"] = json::array();
    std::string system;
    auto push_user = [&](json part) {
        auto& arr = j["contents"];
        bool is_fr = part.contains("functionResponse");
        if (is_fr && !arr.empty() && arr.back()["role"] == "user" && arr.back()["parts"].back().contains("functionResponse"))
            arr.back()["parts"].push_back(part);  // all results of one model turn share one user message
        else
            arr.push_back({{"role", "user"}, {"parts", json::array({part})}});
    };
    for (auto& m : msgs) {
        switch (m.role) {
        case Role::System: system += (system.empty() ? "" : "\n\n") + m.content; break;
        case Role::User: push_user({{"text", m.content}}); break;
        case Role::Assistant: {
            json parts = json::array();
            if (!m.content.empty()) parts.push_back({{"text", m.content}});
            for (auto& c : m.tool_calls) {
                json p = {{"functionCall", {{"name", c.name}, {"args", c.args}}}};
                if (c.extra.is_object() && c.extra.contains("thoughtSignature")) p["thoughtSignature"] = c.extra["thoughtSignature"];
                parts.push_back(p);
            }
            if (parts.empty()) parts.push_back({{"text", "(no response)"}});
            j["contents"].push_back({{"role", "model"}, {"parts", parts}});
            break;
        }
        case Role::Tool:
            push_user({{"functionResponse", {{"name", m.tool_name}, {"response", {{"result", m.content}}}}}});
            break;
        }
    }
    if (!system.empty()) j["systemInstruction"] = {{"parts", json::array({{{"text", system}}})}};
    if (!tools.empty()) {
        json decls = json::array();
        for (auto& t : tools) decls.push_back({{"name", t.name}, {"description", t.description}, {"parameters", clean_schema(t.parameters)}});
        j["tools"] = json::array({{{"functionDeclarations", decls}}});
    }
    return j;
}

ChatResult parse_response(const json& j) {
    ChatResult r;
    if (!j.is_object() || !j.contains("candidates") || !j["candidates"].is_array() || j["candidates"].empty()) {
        r.error = j.is_object() && j.contains("promptFeedback") ? "the request was blocked by Gemini" : "unexpected response (no candidates)";
        return r;
    }
    auto& cand = j["candidates"][0];
    if (cand.contains("content") && cand["content"].contains("parts")) {
        int i = 0;
        for (auto& p : cand["content"]["parts"]) {
            if (p.contains("text") && !p.value("thought", false)) r.text += p["text"].get<std::string>();
            if (p.contains("functionCall")) {
                ToolCall tc;
                tc.id = "call_" + std::to_string(i++);
                tc.name = p["functionCall"].value("name", "");
                tc.args = p["functionCall"].contains("args") && p["functionCall"]["args"].is_object() ? p["functionCall"]["args"] : json::object();
                if (p.contains("thoughtSignature")) tc.extra = {{"thoughtSignature", p["thoughtSignature"]}};
                r.tool_calls.push_back(std::move(tc));
            }
        }
    }
    r.ok = true;
    return r;
}
}  // namespace gemini

}  // namespace vc::agent
