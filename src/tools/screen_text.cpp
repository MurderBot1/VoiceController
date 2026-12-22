#include "tools/screen_text.h"

#include <algorithm>
#include <cmath>

#include "util.h"

namespace vc::tools::screen {
namespace {

// Centre of words [first, last] in screen pixels, as "x,y: ".
std::string at(const Line& seg, size_t first, size_t last, const Mapping& m) {
    double l = seg[first].x, t = seg[first].y, r = l, b = t;
    for (size_t i = first; i <= last; ++i) {
        l = std::min(l, seg[i].x);
        t = std::min(t, seg[i].y);
        r = std::max(r, seg[i].x + seg[i].w);
        b = std::max(b, seg[i].y + seg[i].h);
    }
    long x = m.origin_x + std::lround((l + r) / 2 * m.scale_x);
    long y = m.origin_y + std::lround((t + b) / 2 * m.scale_y);
    return std::to_string(x) + "," + std::to_string(y) + ": ";
}

std::vector<Line> split_at_gaps(const Line& line) {
    double height = 0;
    for (auto& w : line) height = std::max(height, w.h);
    std::vector<Line> out;
    for (auto& w : line) {
        if (out.empty() || w.x - (out.back().back().x + out.back().back().w) > 1.2 * height) out.emplace_back();
        out.back().push_back(w);
    }
    return out;
}

}  // namespace

std::string format_text(const std::vector<Line>& lines, const Mapping& map, const std::string& find, size_t max_chars) {
    const std::string needle = to_lower(trim(find));
    std::string out;
    size_t dropped = 0;
    for (auto& line : lines) {
        for (auto& seg : split_at_gaps(line)) {
            std::string text;
            std::vector<size_t> starts;
            for (auto& w : seg) {
                if (!text.empty()) text += ' ';
                starts.push_back(text.size());
                text += w.text;
            }
            size_t first = 0, last = seg.size() - 1;
            if (!needle.empty()) {
                size_t pos = to_lower(text).find(needle);
                if (pos == std::string::npos) continue;
                for (size_t i = 0; i < starts.size(); ++i) {
                    if (starts[i] <= pos) first = i;
                    if (starts[i] < pos + needle.size()) last = i;
                }
            }
            std::string row = at(seg, first, last, map) + text + "\n";
            if (dropped || out.size() + row.size() > max_chars) ++dropped;
            else out += row;
        }
    }
    if (dropped) out += "(" + std::to_string(dropped) + " more rows not shown; use \"find\" to look for specific text)\n";
    return out;
}

void fit_within(int w, int h, int max_edge, int& out_w, int& out_h) {
    out_w = w;
    out_h = h;
    int longest = std::max(w, h);
    if (longest <= max_edge || longest <= 0) return;
    out_w = std::max(1, (int)std::lround((double)w * max_edge / longest));
    out_h = std::max(1, (int)std::lround((double)h * max_edge / longest));
}

}  // namespace vc::tools::screen
