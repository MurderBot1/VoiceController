#pragma once
#include <windows.h>

#include <functional>
#include <vector>

#include "hw/backend_select.h"

namespace vc {

// First-run window: downloads the speech runtime and models with a progress bar.
// `done(ok, unavailable_gpu_backends)` is called on the UI thread when finished (ok=false if the user quit).
class SetupProgress {
public:
    static void run(HINSTANCE inst, std::vector<Backend> chain, std::function<void(bool, std::vector<Backend>)> done);
};

}  // namespace vc
