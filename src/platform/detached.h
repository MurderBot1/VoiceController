#pragma once
// Starts a program that keeps running after we return (an editor). No shell; argv[0] must be a full path.
#include <string>
#include <vector>

namespace vc::platform {
bool launch_detached(const std::vector<std::string>& argv, const std::string& working_dir, std::string& error);
}  // namespace vc::platform
