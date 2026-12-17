#pragma once
#include <vector>
namespace vc {
// Linear-interpolation resampler (adequate for speech 24 kHz -> 16 kHz).
std::vector<float> resample_linear(const std::vector<float>& in, int from_rate, int to_rate);
}  // namespace vc
