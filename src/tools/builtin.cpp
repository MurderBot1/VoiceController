#include "tools/builtin.h"

namespace vc::tools {
void register_builtin_tools(Registry& r) {
    register_app_tools(r);
    register_system_tools(r);
    register_input_tools(r);
    register_web_tools(r);
    register_file_tools(r);
    register_shell_tools(r);
    register_skill_tools(r);
    register_browser_tools(r);
    register_app_control_tools(r);
    register_create_tool(r);
    register_memory_tools(r);
    register_routine_tools(r);
    register_dev_tools(r);
    register_screen_tools(r);
    register_file_manage_tools(r);
    register_device_tools(r);
    register_process_tools(r);
    register_window_layout_tools(r);
    register_teach_tools(r);
    register_capture_tools(r);
}
}  // namespace vc::tools
