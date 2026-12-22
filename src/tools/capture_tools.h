#pragma once
// screenshot / screen_record / stop_recording / open_last_capture (Windows), shared by the AI tools and the locally
// recognised voice commands.
#include "tools/capture_host.h"

namespace vc::tools::capture {
Host windows_host();
}  // namespace vc::tools::capture
