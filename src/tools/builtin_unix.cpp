// register_builtin_tools() for the full macOS/Linux app (links vc_unix_platform). It lives in the platform module
// (cmake/modules/tools.cmake) and provides the same symbols as tools/builtin_portable.cpp; the link line puts
// vc_unix_platform before vc_portable_core, so this object is selected instead of builtin_portable.o. The portable
// console target (voicecontroller_cli) does not link vc_unix_platform and keeps using builtin_portable.cpp.
//
// The Windows build globs src/*.cpp recursively, so this file compiles (empty) there; the guard keeps it out of the
// Windows link. (Requested: exclude src/tools/builtin_unix.cpp from VC_SOURCES in CMakeLists.txt.)
#ifndef _WIN32
#include "posix/desktop.h"
#include "posix/system_tools.h"
#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "tools/portable_tools.h"

namespace vc::tools {
namespace {
void register_full_unix_tools(Registry& r) {
    uniximpl::register_unix_common_tools(r);
    register_desktop_app_tools(r);
    register_file_manage_tools(r);
    uniximpl::register_system_tools(r, uniximpl::native_system_backend());
    uniximpl::register_unix_process_tools(r);
    register_timer_tools(r);
    register_desktop_input_tools(r);
    register_desktop_layout_tools(r);
    register_desktop_control_tools(r);
    register_desktop_teach_tools(r);
    register_browser_tools_unix(r);
    register_capture_tools(r);
    register_screen_tools(r);
}
}  // namespace

void register_portable_builtin_tools(Registry& r) {
    register_full_unix_tools(r);
    register_skill_tools(r);
    register_create_tool(r);
    register_memory_tools(r);
    register_routine_tools(r);
    register_dev_tools(r);
}

void register_builtin_tools(Registry& r) { register_portable_builtin_tools(r); }
}  // namespace vc::tools
#endif  // !_WIN32
