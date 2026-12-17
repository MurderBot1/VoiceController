#pragma once
#include <filesystem>
#include <string>

namespace vc::install {

// Dev builds (version 0.0.0) run in place and never self-install or auto-update.
bool is_dev_build();

// Windows: copies the running exe to %LOCALAPPDATA%\VoiceController\VoiceController.exe (per-user, no admin).
// macOS/Linux: no-op returning true - the AppImage / .app bundle runs and updates in place wherever it lives.
bool copy_self_to_install_dir(std::string* err);
// Windows: Start Menu shortcut. Linux: ~/.local/share/applications/voicecontroller.desktop. macOS: no-op (true).
bool create_start_menu_shortcut();
// "Start at login":
//   Windows: HKCU\...\Run value; macOS: LaunchAgent ~/Library/LaunchAgents/com.murderbot1.voicecontroller.plist;
//   Linux: XDG autostart entry ~/.config/autostart/voicecontroller.desktop.
bool set_autostart(bool on);
bool autostart_enabled();

// Leftover from a self-update swap (VoiceController.exe.old / VoiceController.app.old / *.AppImage.old).
std::filesystem::path old_exe_path();
void cleanup_old_exe();

// Version printed by `<exe> --version`, or "" if it cannot be determined.
std::string query_exe_version(const std::filesystem::path& exe);
// True if another VoiceController process currently owns the single-instance lock/mutex.
bool another_instance_running();

// ---- macOS / Linux helpers (implemented in src/posix/installer_unix.cpp; pure, testable on any host) ----------
// Quotes one Exec= argument per the freedesktop Desktop Entry spec: double quotes with \ " ` $ escaped, and a
// literal '%' written as "%%".
std::string desktop_entry_quote(const std::string& exec_path);
// Contents of the Linux XDG autostart entry (Exec=<quoted> --autostart) and the application launcher entry.
std::string linux_autostart_desktop(const std::string& exec_path);
std::string linux_launcher_desktop(const std::string& exec_path);
// Contents of the macOS LaunchAgent plist (ProgramArguments = exec_path, --autostart; RunAtLoad).
std::string macos_launch_agent_plist(const std::string& exec_path);
// Pure path rules with explicit HOME / XDG values.
std::filesystem::path linux_autostart_path(const std::string& home, const std::string& xdg_config_home);
std::filesystem::path linux_launcher_path(const std::string& home, const std::string& xdg_data_home);
std::filesystem::path macos_launch_agent_path(const std::string& home);

}  // namespace vc::install
