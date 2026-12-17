#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "hw/gpu_detect.h"

namespace vc::ollama_mgr {

struct Tier {
    const char* size;       // "~8B"
    const char* tag;        // ollama model tag
    const char* blurb;
    double download_gb;
    double need_gb;         // recommended VRAM/RAM
};
const std::vector<Tier>& tiers();
// "Recommended" | "May run slow" | "Requires more memory"
std::string fit_badge(const Tier& t, const HardwareInfo& hw);

struct LocalModel { std::string name; unsigned long long size = 0; };

bool is_running(const std::string& base_url);
bool list_installed(const std::string& base_url, std::vector<LocalModel>* out, std::string* err);
bool is_installed(const std::string& base_url, const std::string& tag);
// progress(status, completed_bytes, total_bytes); total 0 when unknown.
bool pull(const std::string& base_url, const std::string& tag,
          const std::function<void(const std::string&, unsigned long long, unsigned long long)>& progress,
          const std::atomic<bool>* cancel, std::string* err);
bool remove(const std::string& base_url, const std::string& tag, std::string* err);

// Makes sure an Ollama server is reachable: starts it if installed, installs it (official installer) if not.
bool ensure_ready(const std::string& base_url, const std::function<void(const std::string&)>& status,
                  const std::atomic<bool>* cancel, std::string* err);

}  // namespace vc::ollama_mgr
