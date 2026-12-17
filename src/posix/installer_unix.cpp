// macOS/Linux installer equivalents (Windows uses src/install/installer.cpp): autostart entries (LaunchAgent /
// XDG autostart), Linux application launcher entry, leftover cleanup and the --version probe. Unix builds run in
// place: the AppImage or .app bundle is replaced where it lives by the self-updater (src/posix/self_update_unix.cpp).
#include "install/installer.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "platform/process.h"
#include "update/updater.h"
#include "util.h"
#include "version.h"

namespace vc::install {
namespace fs = std::filesystem;

namespace {

std::string env_str(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::string xml_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        case '\'': o += "&apos;"; break;
        default: o += c;
        }
    }
    return o;
}

// Executable that should be started at login / from the launcher.
fs::path entry_exec_path() {
#ifdef __APPLE__
    return exe_path();  // …/VoiceController.app/Contents/MacOS/voicecontroller (a bundle path is not executable)
#else
    fs::path target = updater::update_target_path();  // $APPIMAGE when running the AppImage
    return target.empty() ? exe_path() : target;
#endif
}

}  // namespace

std::string desktop_entry_quote(const std::string& exec_path) {
    std::string out = "\"";
    for (char c : exec_path) {
        if (c == '"' || c == '`' || c == '$' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '%') {
            out += "%%";  // field codes start with %; a literal percent must be doubled
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

std::string linux_autostart_desktop(const std::string& exec_path) {
    return "[Desktop Entry]\n"
           "Type=Application\n"
           "Version=1.0\n"
           "Name=VoiceController\n"
           "Comment=Push-to-talk voice assistant with local speech recognition and text-to-speech\n"
           "Exec=" + desktop_entry_quote(exec_path) + " --autostart\n"
           "Icon=voicecontroller\n"
           "Terminal=false\n"
           "X-GNOME-Autostart-enabled=true\n";
}

std::string linux_launcher_desktop(const std::string& exec_path) {
    return "[Desktop Entry]\n"
           "Type=Application\n"
           "Version=1.0\n"
           "Name=VoiceController\n"
           "GenericName=Voice assistant\n"
           "Comment=Push-to-talk voice assistant with local speech recognition and text-to-speech\n"
           "Exec=" + desktop_entry_quote(exec_path) + "\n"
           "Icon=voicecontroller\n"
           "Terminal=false\n"
           "Categories=AudioVideo;Utility;\n"
           "Keywords=voice;assistant;speech;dictation;stt;tts;\n"
           "StartupNotify=false\n"
           "StartupWMClass=voicecontroller\n"
           "X-GNOME-UsesNotifications=true\n";
}

std::string macos_launch_agent_plist(const std::string& exec_path) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
           "<plist version=\"1.0\">\n"
           "<dict>\n"
           "  <key>Label</key>\n"
           "  <string>com.murderbot1.voicecontroller</string>\n"
           "  <key>ProgramArguments</key>\n"
           "  <array>\n"
           "    <string>" + xml_escape(exec_path) + "</string>\n"
           "    <string>--autostart</string>\n"
           "  </array>\n"
           "  <key>RunAtLoad</key>\n"
           "  <true/>\n"
           "  <key>KeepAlive</key>\n"
           "  <false/>\n"
           "</dict>\n"
           "</plist>\n";
}

fs::path linux_autostart_path(const std::string& home, const std::string& xdg_config_home) {
    fs::path base = !xdg_config_home.empty() ? fs::path(xdg_config_home) : fs::path(home) / ".config";
    return base / "autostart" / "voicecontroller.desktop";
}

fs::path linux_launcher_path(const std::string& home, const std::string& xdg_data_home) {
    fs::path base = !xdg_data_home.empty() ? fs::path(xdg_data_home) : fs::path(home) / ".local" / "share";
    return base / "applications" / "voicecontroller.desktop";
}

fs::path macos_launch_agent_path(const std::string& home) {
    return fs::path(home) / "Library" / "LaunchAgents" / "com.murderbot1.voicecontroller.plist";
}

bool is_dev_build() { return std::string(VC_VERSION_STRING) == "0.0.0"; }

bool copy_self_to_install_dir(std::string*) {
    // macOS runs from /Applications, ~/Applications or anywhere; Linux runs the AppImage from wherever it was saved.
    return true;
}

bool create_start_menu_shortcut() {
#ifdef __APPLE__
    return true;  // macOS has no Start Menu; the .app bundle itself is the launcher entry
#else
    std::string home = env_str("HOME"), xdg = env_str("XDG_DATA_HOME");
    if (home.empty() && xdg.empty()) return false;
    fs::path exec = entry_exec_path();
    if (exec.empty()) return false;
    return write_text_file(linux_launcher_path(home, xdg), linux_launcher_desktop(exec.string()));
#endif
}

bool set_autostart(bool on) {
#ifdef __APPLE__
    std::string home = env_str("HOME");
    if (home.empty()) return false;
    fs::path p = macos_launch_agent_path(home);
    if (!on) {
        std::error_code ec;
        fs::remove(p, ec);
        return !ec || !fs::exists(p, ec);
    }
    fs::path exec = entry_exec_path();
    if (exec.empty()) return false;
    return write_text_file(p, macos_launch_agent_plist(exec.string()));
#else
    std::string home = env_str("HOME"), xdg = env_str("XDG_CONFIG_HOME");
    if (home.empty() && xdg.empty()) return false;
    fs::path p = linux_autostart_path(home, xdg);
    if (!on) {
        std::error_code ec;
        fs::remove(p, ec);
        return !ec || !fs::exists(p, ec);
    }
    fs::path exec = entry_exec_path();
    if (exec.empty()) return false;
    return write_text_file(p, linux_autostart_desktop(exec.string()));
#endif
}

bool autostart_enabled() {
#ifdef __APPLE__
    std::string home = env_str("HOME");
    if (home.empty()) return false;
    std::error_code ec;
    return fs::exists(macos_launch_agent_path(home), ec);
#else
    std::string home = env_str("HOME"), xdg = env_str("XDG_CONFIG_HOME");
    if (home.empty() && xdg.empty()) return false;
    std::error_code ec;
    return fs::exists(linux_autostart_path(home, xdg), ec);
#endif
}

fs::path old_exe_path() {
    fs::path p = updater::update_target_path();
    if (p.empty()) return {};
    p += ".old";
    return p;
}

void cleanup_old_exe() {
    fs::path p = old_exe_path();
    if (p.empty()) return;
    std::error_code ec;
    for (int i = 0; i < 25 && fs::exists(p, ec); ++i) {  // the previous process may still be exiting
        fs::remove_all(p, ec);
        if (!fs::exists(p, ec)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
}

std::string query_exe_version(const fs::path& exe) {
    if (exe.empty()) return {};
    platform::ProcessOptions o;
    o.timeout_ms = 5000;
    o.max_output = 4096;
    auto r = platform::run_process({exe.string(), "--version"}, o);
    if (!r.started) return {};
    auto pos = r.output.rfind(' ');
    return pos == std::string::npos ? std::string() : trim(r.output.substr(pos + 1));
}

}  // namespace vc::install
