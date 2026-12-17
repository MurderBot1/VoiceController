#pragma once
#include <string>
#include <vector>

#include "app/config.h"
#include "hw/gpu_detect.h"

namespace vc {

enum class Backend { Cuda, DirectML, CoreML, Cpu };

const char* backend_name(Backend b);        // "cuda" | "directml" | "coreml" | "cpu"
const char* backend_provider(Backend b);    // sherpa/onnxruntime provider string
std::string backend_label(Backend b);       // human readable
bool backend_from_name(const std::string& s, Backend* out);

// Ordered fallback chain (first = preferred). Always ends with Cpu. Skips backends recorded as failed.
std::vector<Backend> plan_backends(const HardwareInfo& hw, const Config& cfg);

// In auto mode, re-orders `chain` using measured latencies: a GPU backend is only preferred over CPU when it is
// clearly faster (< 80% of the CPU time). Backends without measurements keep their position. No-op when overridden.
std::vector<Backend> order_by_bench(const std::vector<Backend>& chain, const Config& cfg);

}  // namespace vc
