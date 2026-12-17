#pragma once
#include <filesystem>
#include <string>

namespace vc::install {

// Dev builds (version 0.0.0) run in place and never self-install or auto-update.
bool is_dev_build();

// Copies the running exe to %LOCALAPPDATA%\VoiceController\VoiceController.exe (per-user, no admin).
bool copy_self_to_install_dir(std::string* err);
bool create_start_menu_shortcut();
bool set_autostart(bool on);
bool autostart_enabled();

// Leftover from a self-update swap (VoiceController.exe.old).
std::filesystem::path old_exe_path();
void cleanup_old_exe();

// Version printed by `<exe> --version`, or "" if it cannot be determined.
std::string query_exe_version(const std::filesystem::path& exe);
// True if another VoiceController process currently owns the single-instance mutex.
bool another_instance_running();

}  // namespace vc::install
