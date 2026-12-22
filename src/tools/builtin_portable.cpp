// register_builtin_tools() for the portable build. The Windows build uses tools/builtin.cpp (excluded from the
// portable core); the two never link together.
#include "tools/builtin.h"
#include "tools/portable_tools.h"

namespace vc::tools {
void register_portable_builtin_tools(Registry& r) {
    register_portable_tools(r);
    register_skill_tools(r);
    register_create_tool(r);
    register_memory_tools(r);
    register_routine_tools(r);
    register_dev_tools(r);
}

void register_builtin_tools(Registry& r) { register_portable_builtin_tools(r); }
}  // namespace vc::tools
