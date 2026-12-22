#pragma once
// Teach by doing, Windows side: the recorder (input hooks + UI Automation), its on-screen indicator and the review window.
#include <windows.h>

#include <string>

#include "agent/teach.h"

namespace vc::teach::win {

// The control at a screen point, described as a routine step would name it. False when nothing can be said about it.
bool target_at(POINT p, Target* out);

// Shows the recorded steps and saves them as a routine only if the user presses Save. Blocks; closes itself after
// 10 minutes. Returns true when a routine was saved. `abort_event` (optional) closes it unsaved when signalled.
bool review(const Session& s, const std::string& suggested_name, const tools::Registry& reg, HANDLE abort_event = nullptr);

void shutdown();  // discards anything in progress and waits for the recorder thread

}  // namespace vc::teach::win
