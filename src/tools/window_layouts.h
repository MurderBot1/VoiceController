#pragma once
// Windows only: placing windows on monitors, and named layouts stored in <app data>/layouts.json.
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

#include "tools/win_util.h"
#include "tools/window_layout_logic.h"

namespace vc::tools::layout {

struct Monitor {
    Box work;  // physical pixels, taskbar excluded
    bool primary = false;
};
// Numbered from 1 in the order left to right, then top to bottom.
std::vector<Monitor> monitors();

// The visible frame of a window (without the invisible resize border), in physical pixels.
Box visible_box(HWND h);

// Moves a window so that its visible frame covers `f` of the work area. Never takes keyboard focus on purpose.
// False with a reason when Windows refuses (e.g. the window runs as administrator).
bool place_window(HWND h, const Box& work, const Frac& f, bool maximized, std::string* error);

struct SavedWindow {
    std::string process, title;
    int monitor = 1;
    Frac rect;
    bool maximized = false;
};
struct Layout {
    std::string name;
    std::vector<SavedWindow> windows;
};

constexpr size_t kMaxLayouts = 20;
constexpr size_t kMaxWindows = 40;

// Where the given windows are now. Minimized ones are left out.
Layout capture(const std::string& name, const std::vector<WindowInfo>& windows);
// Arranges those of `windows` that the layout names. Returns a readable summary; starts no programs.
std::string apply(const Layout& l, const std::vector<WindowInfo>& windows);

std::vector<Layout> load();
bool find(const std::string& name, Layout& out);
bool upsert(const Layout& l, std::string* error);
bool remove(const std::string& name, std::string* error);
void set_storage_path_for_tests(const std::filesystem::path& p);

}  // namespace vc::tools::layout
