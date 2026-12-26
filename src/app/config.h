#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace vc {

struct Config {
    bool setup_completed = false;

    // push-to-talk
    std::string ptt_button = "xbutton1";  // xbutton1 | xbutton2 | both (legacy; kept in sync on save for older builds)
    std::string ptt_bindings = "mouse:x1";  // "a|b" of Binding strings, see platform/hotkey.h
    std::string dictation_bindings;  // hold to type what you say; empty = dictation off
    bool suppress_default_action = true;
    int min_hold_ms = 200;
    bool paused = false;  // tray "Pause listening": no button is watched until resumed

    // overlay
    std::string corner = "bottom_right";  // bottom_right | bottom_left
    std::string hud_monitor = "primary";  // primary (main monitor) | active (monitor of the foreground window)
    double auto_hide_seconds = 4.0;
    double opacity = 0.92;

    // hardware
    std::string backend_override = "auto";  // auto | cuda | directml | cpu
    std::string last_backend;               // informational
    std::vector<std::string> failed_backends;
    std::string failed_backends_app_version;  // failures are forgiven after an app update
    std::string backend_attempt;            // crash marker: backend being tried when we died
    std::map<std::string, double> bench_ms; // measured warm STT latency per backend (ms) for bench_key
    std::string bench_key;                  // hardware + app version the measurements belong to

    // speech
    bool tts_enabled = true;
    int tts_speaker = 3;       // Kokoro v1.0 speaker id (3 = af_heart)
    double tts_speed = 1.05;

    // llm
    std::string provider = "ollama";  // ollama | openai | anthropic | gemini | groq | openrouter | custom
    std::string base_url = "http://localhost:11434";
    std::string model = "qwen3.5:9b";
    int max_tool_steps = 15;  // tool rounds per command (1..30)
    bool fallback_to_local = false;
    bool select_tools = true;  // send only the tool groups a request needs, not every tool (llm.select_tools)
    std::string local_base_url = "http://localhost:11434";  // used when falling back from a rate-limited cloud provider
    std::string local_model = "qwen3.5:9b";

    // screen reading: screenshot pictures may be sent to a cloud AI (local models get them regardless)
    bool send_screenshots_to_cloud = false;

    // update / install
    std::string update_mode = "auto";  // auto | notify | off
    std::string update_channel = "stable";
    bool autostart = true;
    bool debug_save_audio = false;
    std::string theme = "system";  // system / light / dark

    // Maps a legacy push_to_talk.button value (xbutton1/xbutton2/both) to a ptt_bindings string.
    static std::string migrate_ptt_button(const std::string& legacy_button);

    static Config load();
    bool save() const;
    static std::string default_base_url(const std::string& provider);
    static std::string default_model(const std::string& provider);
};

// Tests: redirect config.json to a scratch path (empty path restores <app_dir>/config.json).
void set_config_path_for_tests(const std::filesystem::path& p);

}  // namespace vc
