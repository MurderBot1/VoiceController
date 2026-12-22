// Window placement and saved layouts. Only windows created here are ever moved.
#include <windows.h>

#include <filesystem>

#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"
#include "tools/window_layouts.h"

namespace layout = vc::tools::layout;
using layout::Box;
using vc::tools::json;

TEST(layout_positions_tile_the_work_area) {
    Box work{-1921, 40, 1921, 1041};  // odd sizes and a monitor left of the primary
    layout::Frac f;
    for (auto& n : layout::position_names()) CHECK(layout::position_frac(n, f));
    CHECK(!layout::position_frac("diagonal", f));
    layout::position_frac("top_left", f);
    Box a = layout::to_box(work, f);
    layout::position_frac("bottom_right", f);
    Box b = layout::to_box(work, f);
    CHECK(a.x == work.x && a.y == work.y);
    CHECK(a.x + a.w == b.x && a.y + a.h == b.y);
    CHECK(b.x + b.w == work.x + work.w && b.y + b.h == work.y + work.h);
    Box back = layout::to_box(work, layout::to_frac(work, {-1000, 100, 640, 480}));
    CHECK(back.x == -1000 && back.y == 100 && back.w == 640 && back.h == 480);
}

TEST(layout_names_and_monitor_choice) {
    CHECK(layout::name_key("Coding") == layout::name_key("my coding layout."));
    CHECK(layout::name_key("coding") != layout::name_key("gaming"));
    CHECK(layout::name_key("layout").empty());
    CHECK(layout::pick_monitor("", 2, 2, 1) == 2);
    CHECK(layout::pick_monitor("primary", 2, 2, 1) == 1);
    CHECK(layout::pick_monitor("other", 2, 2, 1) == 1);
    CHECK(layout::pick_monitor("next", 3, 1, 1) == 2);
    CHECK(layout::pick_monitor("other", 1, 1, 1) == 0);
    CHECK(layout::pick_monitor("3", 2, 1, 1) == 0);
    CHECK(layout::pick_monitor("-1", 2, 1, 1) == 0);
    CHECK(layout::pick_monitor("99999999999999", 2, 1, 1) == 0);
}

TEST(layout_matches_windows_by_program_then_title) {
    std::vector<layout::AppTitle> saved = {{"code.exe", "a.cpp - alpha - Editor"}, {"code.exe", "b.cpp - beta - Editor"},
                                           {"game.exe", "Game"}, {"ApplicationFrameHost.exe", "Calculator"}};
    std::vector<layout::AppTitle> open = {{"Code.exe", "z.cpp - beta - Editor"}, {"code.exe", "y.cpp - alpha - Editor"},
                                          {"ApplicationFrameHost.exe", "Settings"}};
    auto m = layout::match_windows(saved, open);
    CHECK(m[0] == 1 && m[1] == 0 && m[2] == -1 && m[3] == -1);
}

TEST(layout_places_saves_and_restores_own_windows) {
    auto make = [](const wchar_t* title) {
        HWND h = CreateWindowExW(0, L"STATIC", title, WS_OVERLAPPEDWINDOW, 100, 100, 500, 400, nullptr, nullptr, nullptr, nullptr);
        if (h) ShowWindow(h, SW_SHOWNOACTIVATE);
        return h;
    };
    HWND a = make(L"vc layout test A"), b = make(L"vc layout test B");
    CHECK(a && b);
    auto ms = layout::monitors();
    CHECK(!ms.empty());
    if (a && b && !ms.empty()) {
        Box work = ms[0].work;
        auto near_box = [](Box x, Box y) {
            auto d = [](int p, int q) { return p - q <= 2 && q - p <= 2; };
            return d(x.x, y.x) && d(x.y, y.y) && d(x.w, y.w) && d(x.h, y.h);
        };
        layout::Frac left, quarter;
        layout::position_frac("left_half", left);
        layout::position_frac("bottom_right", quarter);
        std::string err;
        CHECK(layout::place_window(a, work, left, false, &err));
        CHECK(layout::place_window(b, work, quarter, false, &err));
        CHECK(near_box(layout::visible_box(a), layout::to_box(work, left)));
        CHECK(near_box(layout::visible_box(b), layout::to_box(work, quarter)));

        std::vector<vc::tools::WindowInfo> mine = {{a, "vc layout test A", "vc_tests.exe"}, {b, "vc layout test B", "vc_tests.exe"}};
        auto saved = layout::capture("test", mine);
        CHECK(saved.windows.size() == 2);
        CHECK(layout::place_window(a, work, quarter, false, &err));
        CHECK(layout::place_window(b, work, left, true, &err));
        CHECK(IsZoomed(b));
        std::string out = layout::apply(saved, mine);
        CHECK(out.find("Arranged 2 of 2") != std::string::npos);
        CHECK(!IsZoomed(b));
        CHECK(near_box(layout::visible_box(a), layout::to_box(work, left)));
        CHECK(near_box(layout::visible_box(b), layout::to_box(work, quarter)));
        CHECK(layout::apply(saved, {mine[0]}).find("Not open: vc_tests.exe") != std::string::npos);

        // The move_window tool, only once it is certain that the title resolves to our own window.
        vc::tools::Registry r;
        vc::tools::register_window_layout_tools(r);
        bool ours = vc::tools::find_window("vc layout test A").hwnd == a;
        CHECK(ours);
        if (ours) {
            ShowWindow(a, SW_SHOWMINNOACTIVE);
            std::string moved = r.find("move_window")->run({{"title", "vc layout test A"}, {"position", "bottom_right"}});
            CHECK(moved.find("Moved") != std::string::npos);
            CHECK(!IsIconic(a));
            if (ms.size() > 1) {  // to the second monitor keeping the relative place, then back
                CHECK(r.find("move_window")->run({{"title", "vc layout test A"}, {"monitor", 2}}).find("monitor 2") != std::string::npos);
                CHECK(near_box(layout::visible_box(a), layout::to_box(ms[1].work, quarter)));
                CHECK(r.find("move_window")->run({{"title", "vc layout test A"}, {"monitor", "1"}}).find("monitor 1") != std::string::npos);
            }
            CHECK(near_box(layout::visible_box(a), layout::to_box(work, quarter)));
        }
    }
    if (a) DestroyWindow(a);
    if (b) DestroyWindow(b);
}

TEST(layout_storage_and_tools) {
    auto path = std::filesystem::temp_directory_path() / "vc_test_layouts.json";
    std::filesystem::remove(path);
    layout::set_storage_path_for_tests(path);
    layout::Layout l{"Coding", {{"vc_no_such_program.exe", "x", 2, {0, 0, .5, 1}, true}}};
    std::string err;
    CHECK(layout::upsert(l, &err));
    CHECK(layout::upsert(l, &err));  // replaces
    CHECK(layout::load().size() == 1);
    layout::Layout got;
    CHECK(layout::find("the coding layout", got));
    CHECK(got.windows.size() == 1 && got.windows[0].monitor == 2 && got.windows[0].maximized && got.windows[0].rect.w == .5);

    vc::tools::Registry r;
    vc::tools::register_window_layout_tools(r);
    CHECK(r.find("apply_layout")->tier == vc::tools::Tier::Safe);
    CHECK(r.find("delete_layout")->tier == vc::tools::Tier::Confirm);
    CHECK(r.find("list_layouts")->run(json::object()).find("Coding") != std::string::npos);
    CHECK(r.find("apply_layout")->run({{"name", "nope"}}).find("Error") == 0);
    CHECK(r.find("move_window")->run(json::object()).find("Error") == 0);
    CHECK(r.find("move_window")->run({{"position", "diagonal"}}).find("Error") == 0);
    CHECK(r.find("delete_layout")->run({{"name", "coding"}}).find("Deleted") == 0);
    CHECK(layout::load().empty());
    layout::set_storage_path_for_tests({});
    std::filesystem::remove(path);
}
