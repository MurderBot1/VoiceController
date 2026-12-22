// Screen reading. The capture test only ever reads a window it creates itself.
#include <windows.h>

#include <cstdio>

#include "test.h"
#include "tools/builtin.h"
#include "tools/screen.h"

using namespace vc::tools;

TEST(screen_text_splits_at_gaps_and_maps_coordinates) {
    std::vector<screen::Line> lines = {{{"File", 10, 10, 30, 10}, {"Edit", 80, 10, 30, 10}},
                                       {{"Save", 10, 40, 40, 10}, {"all", 55, 40, 20, 10}}};
    screen::Mapping map{-1920, 100, 1, 1};
    CHECK(screen::format_text(lines, map, "", 1000) == "-1895,115: File\n-1825,115: Edit\n-1877,145: Save all\n");
    CHECK(screen::format_text(lines, map, "ALL", 1000) == "-1855,145: Save all\n");  // position of the matched word
    CHECK(screen::format_text(lines, map, "missing", 1000).empty());
    CHECK(screen::format_text(lines, map, "", 20).find("2 more rows") != std::string::npos);
    CHECK(screen::format_text(lines, {0, 0, 2, 2}, "file", 1000) == "50,30: File\n");
}

TEST(screen_fit_within_keeps_aspect) {
    int w = 0, h = 0;
    screen::fit_within(3840, 2160, 1568, w, h);
    CHECK(w == 1568 && h == 882);
    screen::fit_within(800, 600, 1568, w, h);
    CHECK(w == 800 && h == 600);
}

TEST(screen_tools_registered) {
    Registry r;
    register_screen_tools(r);
    const Tool* read = r.find("read_screen");
    const Tool* look = r.find("look_at_screen");
    CHECK(read && look);
    CHECK(read && read->private_result && !read->run_with_images);
    CHECK(look && look->private_result && look->run_with_images);
}

namespace {
LRESULT CALLBACK scratch_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT || m == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc = m == WM_PAINT ? BeginPaint(h, &ps) : (HDC)w;
        RECT rc;
        GetClientRect(h, &rc);
        FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
        HFONT f = CreateFontW(-48, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ old = SelectObject(dc, f);
        TextOutW(dc, 40, 60, L"Quarterly Banana Report", 23);
        SelectObject(dc, old);
        DeleteObject(f);
        if (m == WM_PAINT) EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

TEST(screen_capture_and_ocr_of_own_window) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = scratch_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"vc_screen_test";
    RegisterClassW(&wc);
    auto old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // A borderless window that never takes focus.
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"scratch", WS_POPUP, 120, 140, 800, 220, nullptr,
                             nullptr, wc.hInstance, nullptr);
    CHECK(h != nullptr);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    MSG msg;
    for (int i = 0; i < 25; ++i) {  // give the compositor a moment to show it
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(20);
    }

    screen::Capture c = screen::capture_window(h);
    std::vector<screen::Line> lines;
    std::string error;
    if (c.empty()) {
        std::printf("  (skipped: no capture in this session)\n");
    } else {
        CHECK(c.left == 120 && c.top == 140 && c.width == 800 && c.height == 220);
        int w = 0, ht = 0;
        auto img = screen::encode(c, 400, w, ht);
        CHECK(img.mime == "image/png" && !img.data_b64.empty() && w == 400 && ht == 110);
        if (!screen::ocr(c, lines, error)) {
            std::printf("  (OCR skipped: %s)\n", error.c_str());
        } else {
            std::string rows = screen::format_text(lines, {c.left, c.top, 1, 1}, "banana", 500);
            int x = 0, y = 0;
            CHECK(rows.find("Banana") != std::string::npos);
            CHECK(sscanf_s(rows.c_str(), "%d,%d:", &x, &y) == 2);
            CHECK(x > 120 + 150 && x < 120 + 600 && y > 140 + 60 && y < 140 + 130);
            std::printf("  ocr: %s\n  all: %s\n", rows.c_str(), screen::format_text(lines, {c.left, c.top, 1, 1}, "", 500).c_str());
            size_t dark = 0, white = 0;
            for (size_t i = 0; i < c.bgra.size(); i += 4) { dark += c.bgra[i] < 64; white += c.bgra[i] > 192; }
            std::printf("  pixels dark=%zu white=%zu\n", dark, white);
        }
    }
    DestroyWindow(h);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (old) SetThreadDpiAwarenessContext(old);
}
