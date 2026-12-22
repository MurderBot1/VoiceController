// Network-facing provider implementations (Ollama, OpenAI-compatible, Anthropic, Gemini).
#include <algorithm>

#include "net/http.h"
#include "util.h"
#include "agent/types.h"

namespace vc::agent {
namespace {

std::string strip_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

HttpResponse post_json(const std::string& url, std::vector<std::pair<std::string, std::string>> headers, const json& body,
                       const std::atomic<bool>* cancel, int timeout_ms = 90000) {
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers = std::move(headers);
    req.headers.push_back({"Content-Type", "application/json"});
    req.body = body.dump();
    req.timeout_ms = timeout_ms;
    req.cancel = cancel;
    return http_request(req);
}

HttpResponse get(const std::string& url, std::vector<std::pair<std::string, std::string>> headers, int timeout_ms = 15000) {
    HttpRequest req;
    req.url = url;
    req.headers = std::move(headers);
    req.timeout_ms = timeout_ms;
    return http_request(req);
}

ChatResult finish(const HttpResponse& resp, ChatResult (*parse)(const json&)) {
    ChatResult r;
    r.http_status = resp.status;
    if (!resp.error.empty()) { r.error = resp.error; return r; }
    if (!resp.ok()) {
        r.error = error_message_from_body(resp.body, resp.status);
        r.rate_limited = resp.status == 429;
        return r;
    }
    json j = json::parse(resp.body, nullptr, false);
    r = parse(j);
    r.http_status = resp.status;
    return r;
}

// ---------------------------------------------------------------- Ollama
class OllamaProvider : public Provider {
public:
    OllamaProvider(std::string base, std::string model) : base_(strip_slash(std::move(base))), model_(std::move(model)) {}
    std::string id() const override { return "ollama"; }
    bool supports_vision() override { probe(); return vision_; }
    bool images_stay_local() override {
        if (!is_loopback_url(base_) || is_ollama_cloud_model(model_)) return false;
        probe();
        return !remote_;
    }
    ChatResult chat(const std::vector<Message>& m, const std::vector<ToolSpec>& t, const std::atomic<bool>* cancel) override {
        json body = ollama::build_request(model_, m, t);
        auto resp = post_json(base_ + "/api/chat", {}, body, cancel, 180000);
        if (resp.status == 400 && resp.body.find("think") != std::string::npos) {  // model without thinking support
            body.erase("think");
            resp = post_json(base_ + "/api/chat", {}, body, cancel, 180000);
        }
        auto r = finish(resp, ollama::parse_response);
        if (!r.ok && resp.status == 0) r.error = "Can't reach Ollama at " + base_ + " (" + resp.error + ")";
        if (!r.ok && resp.status == 404) r.error = "Model '" + model_ + "' is not installed in Ollama";
        return r;
    }
    TestResult test() override {
        TestResult t;
        auto resp = get(base_ + "/api/tags", {});
        if (!resp.error.empty()) { t.message = "Can't reach Ollama at " + base_ + " (" + resp.error + ")"; return t; }
        if (!resp.ok()) { t.message = error_message_from_body(resp.body, resp.status); return t; }
        json j = json::parse(resp.body, nullptr, false);
        if (j.is_object() && j.contains("models"))
            for (auto& m : j["models"]) t.models.push_back(m.value("name", ""));
        t.ok = true;
        t.message = "Connected to Ollama - " + std::to_string(t.models.size()) + " model(s) installed";
        return t;
    }
private:
    // /api/show: "capabilities" says whether the model sees pictures; "remote_host" marks a cloud-hosted model.
    void probe() {
        if (probed_) return;
        probed_ = true;
        auto resp = post_json(base_ + "/api/show", {}, json{{"model", model_}}, nullptr, 10000);
        if (!resp.ok()) return;  // unknown: assume vision, a rejected request is retried without the picture
        json j = json::parse(resp.body, nullptr, false);
        if (!j.is_object()) return;
        if (j.contains("remote_host") && j["remote_host"].is_string()) remote_ = !j["remote_host"].get<std::string>().empty();
        if (j.contains("capabilities") && j["capabilities"].is_array()) {
            vision_ = false;
            for (auto& c : j["capabilities"]) if (c == "vision") vision_ = true;
        }
    }
    std::string base_, model_;
    bool probed_ = false, vision_ = true, remote_ = false;
};

// ---------------------------------------------------------------- OpenAI-compatible
class OpenAiProvider : public Provider {
public:
    OpenAiProvider(std::string id, std::string base, std::string model, std::string key)
        : id_(std::move(id)), base_(strip_slash(std::move(base))), model_(std::move(model)), key_(std::move(key)) {}
    std::string id() const override { return id_; }
    bool images_stay_local() override { return is_loopback_url(base_); }  // e.g. LM Studio / llama.cpp on this PC
    ChatResult chat(const std::vector<Message>& m, const std::vector<ToolSpec>& t, const std::atomic<bool>* cancel) override {
        auto resp = post_json(base_ + "/chat/completions", auth(), openai::build_request(model_, m, t), cancel);
        auto r = finish(resp, openai::parse_response);
        if (!r.ok && resp.status == 401) r.error = "Invalid or missing API key";
        return r;
    }
    TestResult test() override {
        TestResult t;
        auto resp = get(base_ + "/models", auth());
        if (!resp.error.empty()) { t.message = "Can't reach " + base_ + " (" + resp.error + ")"; return t; }
        if (resp.status == 401 || resp.status == 403) { t.message = "The API key was rejected"; return t; }
        if (!resp.ok()) { t.message = error_message_from_body(resp.body, resp.status); return t; }
        json j = json::parse(resp.body, nullptr, false);
        if (j.is_object() && j.contains("data"))
            for (auto& m : j["data"]) t.models.push_back(m.value("id", ""));
        std::sort(t.models.begin(), t.models.end());
        t.ok = true;
        t.message = "Connected - " + std::to_string(t.models.size()) + " model(s) available";
        return t;
    }
private:
    std::vector<std::pair<std::string, std::string>> auth() const {
        if (key_.empty()) return {};
        return {{"Authorization", "Bearer " + key_}};
    }
    std::string id_, base_, model_, key_;
};

// ---------------------------------------------------------------- Anthropic
class AnthropicProvider : public Provider {
public:
    AnthropicProvider(std::string base, std::string model, std::string key)
        : base_(strip_slash(std::move(base))), model_(std::move(model)), key_(std::move(key)) {}
    std::string id() const override { return "anthropic"; }
    ChatResult chat(const std::vector<Message>& m, const std::vector<ToolSpec>& t, const std::atomic<bool>* cancel) override {
        auto resp = post_json(base_ + "/v1/messages", hdrs(), anthropic::build_request(model_, m, t), cancel);
        auto r = finish(resp, anthropic::parse_response);
        if (!r.ok && resp.status == 401) r.error = "Invalid or missing API key";
        if (!r.ok && resp.status == 529) r.rate_limited = true;  // overloaded
        return r;
    }
    TestResult test() override {
        TestResult t;
        auto resp = get(base_ + "/v1/models?limit=100", hdrs());
        if (!resp.error.empty()) { t.message = "Can't reach Anthropic (" + resp.error + ")"; return t; }
        if (resp.status == 401 || resp.status == 403) { t.message = "The API key was rejected"; return t; }
        if (!resp.ok()) { t.message = error_message_from_body(resp.body, resp.status); return t; }
        json j = json::parse(resp.body, nullptr, false);
        if (j.is_object() && j.contains("data"))
            for (auto& m : j["data"]) t.models.push_back(m.value("id", ""));
        t.ok = true;
        t.message = "Connected to Anthropic - " + std::to_string(t.models.size()) + " model(s) available";
        return t;
    }
private:
    std::vector<std::pair<std::string, std::string>> hdrs() const {
        return {{"x-api-key", key_}, {"anthropic-version", "2023-06-01"}};
    }
    std::string base_, model_, key_;
};

// ---------------------------------------------------------------- Gemini
class GeminiProvider : public Provider {
public:
    GeminiProvider(std::string base, std::string model, std::string key)
        : base_(strip_slash(std::move(base))), model_(std::move(model)), key_(std::move(key)) {}
    std::string id() const override { return "gemini"; }
    ChatResult chat(const std::vector<Message>& m, const std::vector<ToolSpec>& t, const std::atomic<bool>* cancel) override {
        std::string model = model_.rfind("models/", 0) == 0 ? model_.substr(7) : model_;
        auto resp = post_json(base_ + "/v1beta/models/" + model + ":generateContent", {{"x-goog-api-key", key_}},
                              gemini::build_request(m, t, model), cancel);
        auto r = finish(resp, gemini::parse_response);
        if (!r.ok && (resp.status == 400 || resp.status == 403) && resp.body.find("API key") != std::string::npos)
            r.error = "Invalid or missing API key";
        return r;
    }
    TestResult test() override {
        TestResult t;
        auto resp = get(base_ + "/v1beta/models?pageSize=200", {{"x-goog-api-key", key_}});
        if (!resp.error.empty()) { t.message = "Can't reach Google AI (" + resp.error + ")"; return t; }
        if (resp.status == 400 || resp.status == 401 || resp.status == 403) { t.message = "The API key was rejected"; return t; }
        if (!resp.ok()) { t.message = error_message_from_body(resp.body, resp.status); return t; }
        json j = json::parse(resp.body, nullptr, false);
        if (j.is_object() && j.contains("models"))
            for (auto& m : j["models"]) {
                std::string n = m.value("name", "");
                bool can_generate = false;
                if (m.contains("supportedGenerationMethods"))
                    for (auto& g : m["supportedGenerationMethods"]) if (g == "generateContent") can_generate = true;
                if (can_generate) t.models.push_back(n.rfind("models/", 0) == 0 ? n.substr(7) : n);
            }
        t.ok = true;
        t.message = "Connected to Google AI - " + std::to_string(t.models.size()) + " model(s) available";
        return t;
    }
private:
    std::string base_, model_, key_;
};

}  // namespace

std::unique_ptr<Provider> make_provider(const std::string& id, const std::string& base, const std::string& model,
                                        const std::string& key) {
    if (id == "ollama") return std::make_unique<OllamaProvider>(base, model);
    if (id == "anthropic") return std::make_unique<AnthropicProvider>(base, model, key);
    if (id == "gemini") return std::make_unique<GeminiProvider>(base, model, key);
    return std::make_unique<OpenAiProvider>(id, base, model, key);  // openai, groq, openrouter, custom
}

}  // namespace vc::agent
