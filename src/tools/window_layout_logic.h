#pragma once
// The pure part of window placement and saved layouts: names of positions, rectangle arithmetic and matching saved
// windows to open ones. No OS calls, so it can be unit tested.
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace vc::tools::layout {

struct Box {
    int x = 0, y = 0, w = 0, h = 0;
};
// A rectangle as fractions of a monitor's work area, so a layout survives a change of resolution or scaling.
struct Frac {
    double x = 0, y = 0, w = 1, h = 1;
};

inline const std::vector<std::string>& position_names() {
    static const std::vector<std::string> v = {"left_half",   "right_half",  "top_half", "bottom_half",  "top_left", "top_right",
                                               "bottom_left", "bottom_right", "center",  "maximized"};
    return v;
}

inline bool position_frac(const std::string& name, Frac& out) {
    static const Frac f[] = {{0, 0, .5, 1},    {.5, 0, .5, 1},   {0, 0, 1, .5},    {0, .5, 1, .5},   {0, 0, .5, .5},
                             {.5, 0, .5, .5},  {0, .5, .5, .5},  {.5, .5, .5, .5}, {.2, .15, .6, .7}, {0, 0, 1, 1}};
    const auto& names = position_names();
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) { out = f[i]; return true; }
    return false;
}

inline int round_int(double v) { return (int)(v < 0 ? v - 0.5 : v + 0.5); }

// Edges are rounded rather than sizes, so neighbouring halves and quarters meet exactly.
inline Box to_box(const Box& work, const Frac& f) {
    int x0 = work.x + round_int(f.x * work.w), x1 = work.x + round_int((f.x + f.w) * work.w);
    int y0 = work.y + round_int(f.y * work.h), y1 = work.y + round_int((f.y + f.h) * work.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline Frac to_frac(const Box& work, const Box& b) {
    if (work.w <= 0 || work.h <= 0) return {};
    return {double(b.x - work.x) / work.w, double(b.y - work.y) / work.h, double(b.w) / work.w, double(b.h) / work.h};
}

// Keeps a stored rectangle (the file can be edited by hand) reachable on screen.
inline Frac clamp_frac(Frac f) {
    f.w = std::clamp(f.w, 0.05, 8.0);
    f.h = std::clamp(f.h, 0.05, 8.0);
    f.x = std::clamp(f.x, 0.1 - f.w, 0.9);
    f.y = std::clamp(f.y, 0.0, 0.9);
    return f;
}

inline std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// "Coding", "coding layout" and "My coding layout." are the same layout.
inline std::string name_key(const std::string& name) {
    std::string words, word;
    auto flush = [&] {
        if (word != "layout" && word != "my" && word != "the") words += word;
        word.clear();
    };
    for (unsigned char c : name) {
        if (std::isalnum(c) || c >= 128) word += (char)std::tolower(c);
        else if (c != '\'') flush();
    }
    flush();
    return words;
}

// 1-based monitor number for "2", "primary", "next" / "other" (the one after `current`); "" means `current`.
// Returns 0 when there is no such monitor. `current` and `primary` are 1-based.
inline int pick_monitor(const std::string& spec, int count, int current, int primary) {
    std::string s = lower(spec);
    if (s.empty() || s == "current") return current;
    if (s == "primary" || s == "main") return primary;
    if (s == "next" || s == "other") return count > 1 ? current % count + 1 : 0;
    if (s.size() > 2 || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return 0;
    int n = std::stoi(s);
    return n >= 1 && n <= count ? n : 0;
}

struct AppTitle {
    std::string process, title;
};

// How well an open window stands in for a saved one; 0 = not at all. Titles change (documents, tabs), so the program
// decides and the title only ranks, except for the host process that all Store apps share.
inline int match_score(const AppTitle& saved, const AppTitle& open) {
    std::string proc = lower(saved.process);
    if (proc.empty() || proc != lower(open.process)) return 0;
    std::string a = lower(saved.title), b = lower(open.title);
    if (a == b) return 1000;
    size_t tail = 0;  // "main.cpp - Project - Editor": the end names the project and program
    while (tail < a.size() && tail < b.size() && a[a.size() - 1 - tail] == b[b.size() - 1 - tail]) ++tail;
    if (proc == "applicationframehost.exe") return 0;
    return 1 + (int)std::min<size_t>(tail, 998);
}

// For each saved window the index of the open window that takes its place, or -1. Best matches are assigned first and
// no open window is used twice.
inline std::vector<int> match_windows(const std::vector<AppTitle>& saved, const std::vector<AppTitle>& open) {
    struct Pair { int score, s, o; };
    std::vector<Pair> pairs;
    for (int s = 0; s < (int)saved.size(); ++s)
        for (int o = 0; o < (int)open.size(); ++o)
            if (int score = match_score(saved[s], open[o])) pairs.push_back({score, s, o});
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.score > b.score; });
    std::vector<int> out(saved.size(), -1);
    std::vector<bool> used(open.size(), false);
    for (auto& p : pairs)
        if (out[p.s] < 0 && !used[p.o]) { out[p.s] = p.o; used[p.o] = true; }
    return out;
}

}  // namespace vc::tools::layout
