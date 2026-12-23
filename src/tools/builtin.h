#pragma once
#include <string>

#include "tools/registry.h"

namespace vc::tools {
void register_app_tools(Registry&);
void register_system_tools(Registry&);
void register_input_tools(Registry&);
void register_web_tools(Registry&);
void register_file_tools(Registry&);
void register_shell_tools(Registry&);
void register_skill_tools(Registry&);
void register_browser_tools(Registry&);
void register_browser_tools_unix(Registry&);  // macOS/Linux browser tools (A12 browser-unix)
void register_create_tool(Registry&);
void register_memory_tools(Registry&);
void register_routine_tools(Registry&);
void register_dev_tools(Registry&);  // project folders, git, CI, build/test (all platforms)
void register_timer_tools(Registry&);  // timers and reminders (all platforms)
void register_screen_tools(Registry&);  // Windows: read_screen, look_at_screen
void register_file_manage_tools(Registry&);  // create, move, copy, zip, unzip, open, trash, organise (all platforms)
// Windows only.
void register_device_tools(Registry&);
void register_process_tools(Registry&);
bool is_valid_package_id(const std::string& id);
bool is_critical_process(const std::string& name);  // Windows processes end_process refuses
void register_capture_tools(Registry&);  // Windows: screenshot, screen_record
void register_window_layout_tools(Registry&);  // Windows: move_window and saved window layouts
void register_app_control_tools(Registry&);  // Windows: any desktop app via UI Automation
void register_teach_tools(Registry&);        // Windows: start_watching, stop_watching
bool is_readonly_powershell(const std::string& cmd);
}  // namespace vc::tools
