#pragma once
// Platform-independent half of screen reading: turns OCR word boxes into compact text with click coordinates.
#include <string>
#include <vector>

namespace vc::tools::screen {

struct Word {
    std::string text;
    double x = 0, y = 0, w = 0, h = 0;  // pixels of the image that was read
};
using Line = std::vector<Word>;

// Where the read image sits on the desktop: screen = origin + image_pixel * scale.
struct Mapping {
    int origin_x = 0, origin_y = 0;
    double scale_x = 1, scale_y = 1;
};

// One "x,y: text" row per piece of text, x,y being its centre in virtual-screen pixels. OCR lines are split at wide
// gaps (menu items, columns). With `find`, only matching rows are kept and x,y is the centre of the matched words.
std::string format_text(const std::vector<Line>& lines, const Mapping& map, const std::string& find, size_t max_chars);

// Size that fits within `max_edge` on the long side, keeping the aspect ratio (never enlarges).
void fit_within(int w, int h, int max_edge, int& out_w, int& out_h);

}  // namespace vc::tools::screen
