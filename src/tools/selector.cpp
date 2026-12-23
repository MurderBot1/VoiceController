#include "tools/selector.h"

#include <algorithm>
#include <cctype>
#include <map>

namespace vc::tools {
namespace {

struct Group {
    const char* name;
    const char* about;  // shown to the model in load_tools
    std::vector<const char*> tools;
    std::vector<const char*> words;  // words or phrases, matched whole (a trailing "s" is also accepted)
};

// open_app, open_url, web_search and window_action are deliberately in no group: always sent. Keep that list short:
// a small model tends to misuse whatever is listed instead of calling load_tools.
const std::vector<Group>& groups() {
    static const std::vector<Group> g = {
        {"windows", "list, switch to and close open windows",
         {"list_windows", "focus_window", "close_app"},
         {"window", "minimize", "maximize", "restore", "snap", "close", "quit", "exit", "kill", "switch", "focus",
          "bring up", "go back to", "running", "open apps"}},
        {"app_ui", "click, type and read inside desktop apps",
         {"app_snapshot", "app_click", "app_type", "app_drag", "app_get_text", "wait_for_window"},
         {"click", "double click", "right click", "drag", "button", "menu", "checkbox", "check box", "dropdown",
          "drop down", "select", "tick", "choose", "text box", "text field", "dialog", "popup", "pop up", "in the app",
          "press ok", "press the", "wait for", "fill in"}},
        {"browser", "read and control the web browser page and tabs",
         {"browser_snapshot", "browser_click", "browser_type", "browser_navigate", "browser_get_text", "browser_tabs"},
         {"browser", "tab", "page", "website", "web site", "site", "link", "chrome", "edge", "firefox", "brave", "url",
          "go to", "navigate", "article", "sign in", "log in", "address bar", "search box"}},
        {"screen", "look at and read what is on the screen",
         {"read_screen", "look_at_screen"},
         {"screen", "see", "look at", "looking at", "what s on", "what is on", "what does", "what is this",
          "what s this", "read this", "read that", "read me", "error message", "showing", "visible", "on my monitor"}},
        {"input", "type text, press keys and shortcuts, scroll",
         {"type_text", "press_hotkey", "scroll"},
         {"type", "press", "hit", "key", "keyboard", "shortcut", "control", "ctrl", "alt", "enter", "escape", "undo",
          "redo", "save", "select all", "paste", "zoom", "refresh", "reload", "scroll", "page down", "page up",
          "dictate"}},
        {"audio", "volume, mute, media playback and audio devices",
         {"get_volume", "set_volume", "toggle_mute", "media_control", "list_audio_outputs", "set_audio_output",
          "list_app_volumes", "set_app_volume"},
         {"volume", "mute", "unmute", "loud", "louder", "quiet", "quieter", "sound", "audio", "music", "song", "track",
          "play", "pause", "resume", "skip", "next", "previous", "speaker", "headphone", "headset", "turn it up",
          "turn it down", "turn up", "turn down", "media"}},
        {"system", "brightness, Wi-Fi, Bluetooth, dark mode, power, lock and PC status",
         {"get_system_stats", "lock_screen", "get_brightness", "set_brightness", "get_radios", "set_radio", "dark_mode",
          "power_action"},
         {"brightness", "bright", "brighter", "dim", "dimmer", "wifi", "wi fi", "bluetooth", "internet", "dark mode",
          "light mode", "theme", "shut down", "shutdown", "restart", "reboot", "sleep", "hibernate", "lock", "power off",
          "turn off the computer", "turn off my computer", "turn off the pc", "battery", "cpu", "ram", "memory usage",
          "disk", "storage", "system", "stats", "uptime", "much memory"}},
        {"processes", "list and end processes",
         {"list_processes", "end_process"},
         {"process", "processes", "task", "kill", "end", "frozen", "hung", "not responding", "hogging",
          "using the most", "using all", "slow"}},
        {"timers", "timers and reminders",
         {"set_timer", "list_timers", "cancel_timer", "snooze_timer"},
         {"timer", "remind", "reminder", "alarm", "countdown", "wake me", "minute", "second", "hour", "snooze"}},
        {"software", "install and update applications",
         {"winget_search", "winget_list_updates", "winget_install", "winget_update"},
         {"install", "uninstall", "update", "upgrade", "winget", "download the app"}},
        {"files", "find, read, write, move, zip and delete files and folders",
         {"search_files", "read_file", "write_note", "create_folder", "move_files", "copy_files", "rename_file",
          "zip_files", "unzip_file", "open_path", "delete_to_recycle_bin", "organize_folder"},
         {"file", "folder", "directory", "directories", "document", "download", "desktop", "pdf", "zip", "unzip",
          "archive", "extract", "compress", "7z", "rar", "tar", "unrar", "move", "copy", "rename", "delete", "trash", "recycle", "organize",
          "organise", "sort", "tidy", "clean up", "note", "write down", "jot", "find", "where is", "where s",
          "search for", "picture", "photo", "screenshot", "spreadsheet", "resume"}},
        {"clipboard", "read and set the clipboard",
         {"get_clipboard", "set_clipboard"},
         {"clipboard", "copy", "copied", "paste"}},
        {"memory", "remember and forget facts about the user",
         {"remember", "list_memories", "forget"},
         {"remember", "forget", "memory", "memories", "know about me", "my name is", "i prefer", "from now on"}},
        {"routines", "save and run routines (several actions at once)",
         {"save_routine", "list_routines", "run_routine", "delete_routine"},
         {"routine", "mode", "macro", "every day", "every morning", "every night", "when i open", "run my",
          "start my"}},
        {"shell", "run a shell command when nothing else fits",
         {"run_powershell", "run_shell"},
         {"powershell", "shell", "command", "terminal", "script", "ip address"}},
        {"layouts", "move windows between monitors and save window layouts",
         {"list_monitors", "move_window", "save_layout", "apply_layout", "list_layouts", "delete_layout"},
         {"monitor", "layout", "left half", "right half", "quarter", "corner", "side by side", "move", "centre", "center",
          "other screen", "second screen"}},
        {"dev", "developer projects: open, git, CI status, build and test",
         {"register_project", "list_projects", "remove_project", "set_project_command", "open_project", "git_status",
          "git_log", "git_pull", "ci_status", "run_project_command"},
         {"project", "git", "commit", "pull", "repo", "repository", "branch", "ci", "pipeline", "build", "test",
          "compile", "editor"}},
        {"capture", "screenshots and screen recording",
         {"screenshot", "screen_record", "stop_recording", "open_last_capture"},
         {"screenshot", "screen shot", "screen record", "screen recording", "record", "recording", "capture", "snip",
          "screencast", "screen grab"}},
        {"teach", "record what the user does and replay it",
         {"start_watching", "stop_watching", "ui_step"},
         {"watch what i do", "watch me", "record what i", "stop watching", "teach", "learn this"}},
        {"authoring", "create or delete skills and tools for this assistant",
         {"create_skill", "create_tool", "delete_tool"},
         {"skill", "tool", "teach", "ability", "learn to", "learn how"}},
    };
    return g;
}

// Small MCP setups are always sent; larger ones only for requests that name the server or a tool of it.
constexpr size_t kAlwaysSendMcp = 8;

std::string normalize(const std::string& s) {
    std::string out = " ";
    for (unsigned char c : s) {
        if (std::isalnum(c) || c >= 0x80) out += c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
        else if (out.back() != ' ') out += ' ';
    }
    if (out.back() != ' ') out += ' ';
    return out;
}

bool has_word(const std::string& norm, const std::string& word) {
    return norm.find(" " + word + " ") != std::string::npos || norm.find(" " + word + "s ") != std::string::npos;
}

bool is_mcp(const std::string& group) { return group.rfind("mcp:", 0) == 0; }

// Verbs and filler that appear in many MCP tool names and in many requests.
bool generic_word(const std::string& w) {
    static const std::set<std::string> g = {"get", "set", "list", "add", "new", "all", "the", "run", "open", "create",
                                            "delete", "update", "search", "read", "write", "find", "show", "mcp"};
    return w.size() < 3 || g.count(w) > 0;
}

}  // namespace

std::string group_of(const std::string& name) {
    if (name.rfind("mcp__", 0) == 0) {
        size_t end = name.find("__", 5);
        return "mcp:" + name.substr(5, end == std::string::npos ? end : end - 5);
    }
    static const std::map<std::string, std::string> by_tool = [] {
        std::map<std::string, std::string> m;
        for (auto& g : groups())
            for (auto* t : g.tools) m[t] = g.name;
        return m;
    }();
    auto it = by_tool.find(name);
    return it == by_tool.end() ? std::string() : it->second;
}

std::set<std::string> match_groups(const std::string& text, const std::string& foreground_process) {
    std::set<std::string> out;
    const std::string norm = normalize(text);
    for (auto& g : groups())
        for (auto* w : g.words)
            if (has_word(norm, w)) { out.insert(g.name); break; }

    // In a browser, "click ..." and "what does this say" are about the page.
    const std::string proc = normalize(foreground_process);
    for (auto* b : {"chrome", "msedge", "firefox", "brave", "opera", "vivaldi", "safari", "chromium"})
        if (proc.find(b) != std::string::npos && (out.count("app_ui") || out.count("screen") || out.count("input"))) {
            out.insert("browser");
            break;
        }
    return out;
}

Selector::Selector(std::vector<agent::ToolSpec> all, bool enabled) : all_(std::move(all)), enabled_(enabled) {
    size_t mcp = 0;
    for (auto& t : all_) mcp += is_mcp(group_of(t.name)) ? 1 : 0;
    if (mcp <= kAlwaysSendMcp)
        for (auto& t : all_)
            if (std::string g = group_of(t.name); is_mcp(g)) groups_.insert(g);
}

void Selector::add_request(const std::string& text, const std::string& foreground_process, const std::string& skills_text) {
    for (auto& g : match_groups(text, foreground_process)) groups_.insert(g);
    // The routines section of the prompt tells the model to call run_routine, so that one must be there.
    if (skills_text.find("run_routine") != std::string::npos) names_.insert("run_routine");

    const std::string norm = normalize(text);
    for (auto& t : all_) {
        const std::string g = group_of(t.name);
        if (!is_mcp(g) || groups_.count(g)) continue;
        // "mcp__<server>__<tool>": match the server name or a distinctive word of the tool name.
        for (auto& part : {normalize(t.name.substr(5))}) {
            size_t a = 1;
            while (a < part.size()) {
                size_t b = part.find(' ', a);
                const std::string w = part.substr(a, b - a);
                if (!generic_word(w) && has_word(norm, w)) groups_.insert(g);
                a = b + 1;
            }
        }
    }
}

void Selector::add_tool(const std::string& name) {
    if (std::string g = group_of(name); !g.empty()) groups_.insert(g);
}

bool Selector::is_offered(const agent::ToolSpec& t) const {
    if (!enabled_) return true;
    const std::string g = group_of(t.name);
    return g.empty() || groups_.count(g) > 0 || names_.count(t.name) > 0;
}

bool Selector::hiding() const {
    return std::any_of(all_.begin(), all_.end(), [&](const agent::ToolSpec& t) { return !is_offered(t); });
}

std::set<std::string> Selector::hidden_groups() const {
    std::set<std::string> out;
    for (auto& t : all_)
        if (!is_offered(t)) out.insert(group_of(t.name));
    return out;
}

bool Selector::is_group(const std::string& name) const {
    return enabled_ && !name.empty() &&
           std::any_of(all_.begin(), all_.end(), [&](const agent::ToolSpec& t) { return group_of(t.name) == name; });
}

std::vector<agent::ToolSpec> Selector::offered() const {
    std::vector<agent::ToolSpec> out;
    for (auto& t : all_)
        if (is_offered(t)) out.push_back(t);
    const auto hidden = hidden_groups();
    if (hidden.empty()) return out;

    std::string about = "Make more tools available when none of the listed ones can do the request. Groups:";
    agent::json names = agent::json::array();
    for (auto& g : groups())
        if (hidden.count(g.name)) {
            about += std::string("\n") + g.name + ": " + g.about;
            names.push_back(g.name);
        }
    for (auto& h : hidden)
        if (is_mcp(h)) {
            about += "\n" + h + ": tools of the connected server '" + h.substr(4) + "'";
            names.push_back(h);
        }
    out.push_back({kLoadTools, about,
                   {{"type", "object"},
                    {"properties", {{"groups", {{"type", "array"}, {"items", {{"type", "string"}, {"enum", names}}}}}}},
                    {"required", {"groups"}}}});
    return out;
}

std::string Selector::load(const agent::json& args) {
    // Small models send a bare string or a comma list as often as a real array.
    std::string wanted;
    if (args.is_object())
        for (auto& [key, value] : args.items()) wanted += " " + (value.is_string() ? value.get<std::string>() : value.dump());
    std::replace_if(wanted.begin(), wanted.end(), [](char c) { return c == '"' || c == ',' || c == '[' || c == ']'; }, ' ');
    wanted += " ";

    std::set<std::string> known;
    for (auto& t : all_)
        if (std::string g = group_of(t.name); !g.empty()) known.insert(g);
    std::string loaded;
    for (auto& g : known) {
        if (wanted.find(" " + g + " ") == std::string::npos) continue;
        groups_.insert(g);
        for (auto& t : all_)
            if (group_of(t.name) == g) loaded += (loaded.empty() ? "" : ", ") + t.name;
    }
    if (!loaded.empty()) return "Now available: " + loaded + ". Call the one you need.";
    std::string names;
    for (auto& g : hidden_groups()) names += (names.empty() ? "" : ", ") + g;
    return "Error: no such group. Choose from: " + (names.empty() ? std::string("(everything is loaded)") : names);
}

}  // namespace vc::tools
