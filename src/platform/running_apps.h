#pragma once
#include <set>
#include <string>

namespace vc::platform {
// Names of the running processes, lower case, without ".exe". Used by routine "when an app opens" triggers.
std::set<std::string> running_apps();
}  // namespace vc::platform
