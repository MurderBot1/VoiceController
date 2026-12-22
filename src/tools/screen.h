#pragma once
// Windows screen capture + local OCR. All coordinates are physical virtual-screen pixels.
#include <windows.h>

#include <string>
#include <vector>

#include "agent/types.h"
#include "tools/screen_text.h"

namespace vc::tools::screen {

struct Capture {
    int left = 0, top = 0, width = 0, height = 0;  // area on the virtual screen
    std::vector<unsigned char> bgra;               // top-down, 4 bytes per pixel
    bool empty() const { return bgra.empty(); }
};

// The window's own content (also when partly covered), cropped to its visible frame. Empty on failure.
Capture capture_window(HWND hwnd);
// Monitor `index` (1-based, left to right); 0 = the monitor of the foreground window.
Capture capture_monitor(int index);

// Recognises text with the OCR built into Windows. False with `error` set when OCR is not available.
bool ocr(const Capture& c, std::vector<Line>& lines, std::string& error);

// Full-size PNG file contents.
bool encode_png(const Capture& c, std::vector<unsigned char>& out);

// PNG (JPEG if the PNG is large), at most `max_edge` pixels on the long side. Empty data_b64 on failure.
agent::Image encode(const Capture& c, int max_edge, int& out_w, int& out_h);

}  // namespace vc::tools::screen
