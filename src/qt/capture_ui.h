#pragma once
// The screen recorder's windows on macOS and Linux (the counterpart of tools/capture_ui_win.cpp): the "REC" indicator
// with its Stop button, the drag-to-select region overlay, and putting a screenshot on the clipboard.

namespace vc::qt {
void install_capture_ui();  // after the QApplication exists
}  // namespace vc::qt
