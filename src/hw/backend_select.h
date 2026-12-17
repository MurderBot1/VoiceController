#pragma once
#include <string>
#include <vector>

#include "app/config.h"
#include "hw/gpu_detect.h"

namespace vc {

enum class Backend { Cuda, DirectML, Cpu };

const char* backend_name(Backend b);        // "cuda" | "directml" | "cpu"
const char* backend_provider(Backend b);    // sherpa/onnxruntime provider string
std::string backend_label(Backend b);       // human readable
bool backend_from_name(const std::string& s, Backend* out);

// Ordered fallback chain (first = preferred). Always ends with Cpu. Skips backends recorded as failed.
std::vector<Backend> plan_backends(const HardwareInfo& hw, const Config& cfg);

}  // namespace vc
