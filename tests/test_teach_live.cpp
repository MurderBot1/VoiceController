// Live check of teach-by-doing against a scratch window (tests/live/scratch_window.ps1); skipped unless
// VC_LIVE_TEACH_TEST=<its title>. No input hooks are installed: nothing the user does is observed.
#include <cstdio>
#include <cstdlib>

#include "test.h"
#include "tools/builtin.h"
#include "tools/invoke.h"
#include "tools/teach_win.h"
#include "tools/win_util.h"
#include "util.h"

using namespace vc;
using vc::tools::json;

TEST(teach_live) {
    const char* title = std::getenv("VC_LIVE_TEACH_TEST");
    if (!title) return;
    tools::Registry r;
    tools::register_builtin_tools(r);
    std::vector<std::string> asked;
    tools::ScopedCall scope({"", [&](const std::string& what) { asked.push_back(what); return true; }, {}, nullptr});
    auto step = [&](json a) {
        a["app"] = "powershell.exe";
        a["window"] = title;
        std::string out = tools::invoke(r, "ui_step", a).result;
        std::printf("> ui_step %s\n%s\n", a.dump().c_str(), out.c_str());
        return out;
    };
    auto w = tools::find_window(title);
    bool found = w.hwnd && tools::window_title(w.hwnd) == title;
    CHECK(found);
    if (!found) return;

    CHECK(step({{"action", "click"}, {"role", "button"}, {"name", "Press me"}}).find("Clicked") == 0);
    CHECK(step({{"action", "type"}, {"role", "textbox"}, {"name", "Notes"}, {"value", "taught text"}}).find("Typed") == 0);
    CHECK(tools::invoke(r, "app_get_text", {{"window", title}}).result.find("taught text") != std::string::npos);
    CHECK(step({{"action", "type"}, {"role", "textbox"}, {"name", "Secret"}, {"value", "no"}}).find("password") != std::string::npos);
    CHECK(step({{"action", "click"}, {"role", "button"}, {"name", "No such button"}}).find("Cannot find") != std::string::npos);
    size_t before = asked.size();
    CHECK(step({{"action", "click"}, {"role", "button"}, {"name", "Delete file"}}).find("Clicked") == 0);
    CHECK(asked.size() == before + 1);  // risky label: the normal approval applies
    CHECK(step({{"action", "key"}, {"keys", "escape"}}).find("Pressed") == 0);

    // What the recorder would call the control under a point of the scratch window.
    RECT rc{};
    GetWindowRect(w.hwnd, &rc);
    int named = 0;
    for (int y = rc.top + 30; y < rc.top + 130; y += 6)
        for (int x = rc.left + 15; x < rc.left + 200; x += 20) {
            POINT p{x, y};
            HWND at = WindowFromPoint(p);
            if (!at || GetAncestor(at, GA_ROOT) != w.hwnd) continue;
            teach::Target t;
            if (teach::win::target_at(p, &t) && t.role == "button" && t.name == "Press me" && t.app == "powershell.exe") ++named;
        }
    CHECK(named > 0);

    if (std::getenv("VC_LIVE_REVIEW")) {  // shows the review window (closes itself via the event)
        teach::Session s;
        teach::Target t;
        t.app = "editor.exe";
        t.role = "button";
        t.name = "New";
        s.click(t, teach::Click::Left);
        t.role = "textbox";
        t.name = "Title";
        s.focus(t, "");
        s.typing(t, "Weekly report");
        s.enter(t);
        HANDLE close = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE timer = CreateThread(nullptr, 0, [](void* e) -> DWORD { Sleep(5000); SetEvent((HANDLE)e); return 0; }, close, 0, nullptr);
        CHECK(!teach::win::review(s, "weekly report", r, close));  // never saved without a press
        WaitForSingleObject(timer, INFINITE);
        CloseHandle(timer);
        CloseHandle(close);
    }
}
