#pragma once
// Installing and updating apps through the WinGet COM API (Microsoft.Management.Deployment), served by App Installer,
// which ships with Windows. winget.exe is never run; if the API cannot be used, the answer says so.
#include <atomic>
#include <string>

namespace vc::winget {

// Each returns the answer for the assistant; failures start with "Error: ". Package ids must already be validated.
std::string search(const std::string& query, const std::atomic<bool>* cancel);
std::string list_updates(const std::atomic<bool>* cancel);
std::string install(const std::string& id, const std::atomic<bool>* cancel);
std::string update(const std::string& id, const std::atomic<bool>* cancel);  // empty id = everything with an update

}  // namespace vc::winget
