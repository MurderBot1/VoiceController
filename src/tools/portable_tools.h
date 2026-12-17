#pragma once
#include "tools/registry.h"

namespace vc::tools {
// Built-in tools for macOS/Linux, implemented with system commands through platform::run_process (no shell, except
// run_shell). Tool names and schemas match the Windows tools of the same name. A no-op on Windows.
void register_portable_tools(Registry& r);
// Registers the portable tool set plus the skill tool.
void register_portable_builtin_tools(Registry& r);
}  // namespace vc::tools
