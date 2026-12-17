#include "app/config.h"

#include <nlohmann/json.hpp>

#include "util.h"

namespace vc {
using nlohmann::json;

static std::filesystem::path config_path() { return app_dir() / L"config.json"; }

std::string Config::default_base_url(const std::string& p) {
    if (p == "ollama") return "http://localhost:11434";
    if (p == "openai") return "https://api.openai.com/v1";
    if (p == "groq") return "https://api.groq.com/openai/v1";
    if (p == "openrouter") return "https://openrouter.ai/api/v1";
    if (p == "anthropic") return "https://api.anthropic.com";
    if (p == "gemini") return "https://generativelanguage.googleapis.com";
    return "http://localhost:1234/v1";  // custom (LM Studio default)
}

std::string Config::default_model(const std::string& p) {
    if (p == "ollama") return "qwen3.5:9b";
    if (p == "openai") return "gpt-4o-mini";
    if (p == "groq") return "openai/gpt-oss-120b";
    if (p == "openrouter") return "openai/gpt-oss-120b:free";
    if (p == "anthropic") return "claude-haiku-5-5";
    if (p == "gemini") return "gemini-2.5-flash";
    return "";
}

template <class T>
static void get(const json& j, const char* k, T& out) {
    if (j.contains(k)) {
        try { out = j.at(k).get<T>(); } catch (...) {}
    }
}

Config Config::load() {
    Config c;
    std::string text;
    if (!read_text_file(config_path(), text)) return c;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return c;
    get(j, "setup_completed", c.setup_completed);
    if (j.contains("push_to_talk")) {
        auto& p = j["push_to_talk"];
        get(p, "button", c.ptt_button);
        get(p, "suppress_default_action", c.suppress_default_action);
        get(p, "min_hold_ms", c.min_hold_ms);
    }
    if (j.contains("overlay")) {
        auto& o = j["overlay"];
        get(o, "corner", c.corner);
        get(o, "monitor", c.hud_monitor);
        get(o, "auto_hide_seconds", c.auto_hide_seconds);
        get(o, "opacity", c.opacity);
    }
    if (j.contains("hardware")) {
        auto& h = j["hardware"];
        get(h, "backend_override", c.backend_override);
        get(h, "last_backend", c.last_backend);
        get(h, "failed_backends", c.failed_backends);
        get(h, "failed_backends_app_version", c.failed_backends_app_version);
        get(h, "backend_attempt", c.backend_attempt);
        get(h, "bench_ms", c.bench_ms);
        get(h, "bench_key", c.bench_key);
    }
    if (j.contains("tts")) {
        auto& t = j["tts"];
        get(t, "enabled", c.tts_enabled);
        get(t, "speaker", c.tts_speaker);
        get(t, "speed", c.tts_speed);
    }
    if (j.contains("llm")) {
        auto& l = j["llm"];
        get(l, "provider", c.provider);
        get(l, "base_url", c.base_url);
        get(l, "model", c.model);
        get(l, "max_tool_steps", c.max_tool_steps);
        get(l, "fallback_to_local", c.fallback_to_local);
        get(l, "local_base_url", c.local_base_url);
        get(l, "local_model", c.local_model);
    }
    if (j.contains("update")) {
        auto& u = j["update"];
        get(u, "mode", c.update_mode);
        get(u, "channel", c.update_channel);
    }
    get(j, "autostart", c.autostart);
    get(j, "theme", c.theme);
    get(j, "debug_save_audio", c.debug_save_audio);
    if (c.min_hold_ms < 0) c.min_hold_ms = 0;
    if (c.max_tool_steps < 1) c.max_tool_steps = 1;
    if (c.max_tool_steps > 10) c.max_tool_steps = 10;
    return c;
}

bool Config::save() const {
    json j;
    j["setup_completed"] = setup_completed;
    j["push_to_talk"] = {{"button", ptt_button}, {"suppress_default_action", suppress_default_action},
                         {"min_hold_ms", min_hold_ms}};
    j["overlay"] = {{"corner", corner}, {"monitor", hud_monitor}, {"auto_hide_seconds", auto_hide_seconds}, {"opacity", opacity}};
    j["hardware"] = {{"backend_override", backend_override}, {"last_backend", last_backend},
                     {"failed_backends", failed_backends}, {"failed_backends_app_version", failed_backends_app_version},
                     {"backend_attempt", backend_attempt}, {"bench_ms", bench_ms}, {"bench_key", bench_key}};
    j["tts"] = {{"enabled", tts_enabled}, {"speaker", tts_speaker}, {"speed", tts_speed}};
    j["llm"] = {{"provider", provider}, {"base_url", base_url}, {"model", model},
                {"max_tool_steps", max_tool_steps}, {"fallback_to_local", fallback_to_local},
                {"local_base_url", local_base_url}, {"local_model", local_model}};
    j["update"] = {{"mode", update_mode}, {"channel", update_channel}};
    j["autostart"] = autostart;
    j["theme"] = theme;
    j["debug_save_audio"] = debug_save_audio;
    return write_text_file(config_path(), j.dump(2));
}

}  // namespace vc
