#include "audio/resample.h"

#include <cmath>

namespace vc {
std::vector<float> resample_linear(const std::vector<float>& in, int from, int to) {
    if (in.empty() || from == to) return in;
    size_t n = (size_t)((double)in.size() * to / from);
    std::vector<float> out(n);
    double ratio = (double)from / to;
    for (size_t i = 0; i < n; ++i) {
        double pos = i * ratio;
        size_t i0 = (size_t)pos;
        size_t i1 = i0 + 1 < in.size() ? i0 + 1 : i0;
        float f = (float)(pos - (double)i0);
        out[i] = in[i0] * (1 - f) + in[i1] * f;
    }
    return out;
}
}  // namespace vc
