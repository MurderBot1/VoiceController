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
}
}  // namespace vc::tools
