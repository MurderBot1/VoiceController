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
void register_screen_tools(Registry&);  // Windows: read_screen, look_at_screen
bool is_readonly_powershell(const std::string& cmd);
}  // namespace vc::tools
