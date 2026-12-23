#pragma once
// Volume, output devices and per-app volume through the PulseAudio protocol (PulseAudio and PipeWire's pulse server).
// libpulse is loaded at run time, so the app still starts on a system without it.
#include "posix/system_tools.h"

namespace vc::tools::uniximpl {
void add_pulse_audio(SystemBackend& b);
}
