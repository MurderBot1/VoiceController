// Screen recording and screenshots for real, but only of a window created here. The files are decoded again with Media
// Foundation / WIC and deleted afterwards.
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "test.h"
#include "tools/capture_win.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;
using namespace vc;
namespace fs = std::filesystem;

namespace {

void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// The first monitor that is not the main one, so the tests do not flash over whatever is being worked on. With one
// monitor, that one.
MONITORINFO test_monitor() {
    MONITORINFO found{sizeof(found), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &found);
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM out) -> BOOL {
            MONITORINFO mi{sizeof(mi), {}, {}, 0};
            if (!GetMonitorInfoW(m, &mi) || (mi.dwFlags & MONITORINFOF_PRIMARY)) return TRUE;
            *reinterpret_cast<MONITORINFO*>(out) = mi;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

// A topmost window, red above and blue below (so an upside down picture shows), at the top centre of that monitor:
// where the recording indicator appears, which must not be in the picture.
struct TestWindow {
    static constexpr int kW = 480, kH = 320;
    HWND hwnd = nullptr;
    RECT rect{};
    std::thread thread;
    std::atomic<bool> ready{false};

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            RECT top{0, 0, r.right, r.bottom / 2}, bottom{0, r.bottom / 2, r.right, r.bottom};
            HBRUSH red = CreateSolidBrush(RGB(220, 20, 20)), blue = CreateSolidBrush(RGB(20, 20, 220));
            FillRect(dc, &top, red);
            FillRect(dc, &bottom, blue);
            DeleteObject(red);
            DeleteObject(blue);
            EndPaint(h, &ps);
            return 0;
        }
        if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
        if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(h, m, w, l);
    }

    TestWindow() {
        thread = std::thread([this] {
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            WNDCLASSW wc{};
            wc.lpfnWndProc = proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"VcCaptureTest";
            RegisterClassW(&wc);
            const MONITORINFO mi = test_monitor();
            const int x = (mi.rcWork.left + mi.rcWork.right - kW) / 2, y = mi.rcWork.top;
            hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"vc capture test window",
                                   WS_POPUP | WS_VISIBLE, x, y, kW, kH, nullptr, nullptr, wc.hInstance, nullptr);
            GetWindowRect(hwnd, &rect);
            UpdateWindow(hwnd);
            ready = true;
            MSG m;
            while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
        });
        while (!ready) pause_ms(10);
        pause_ms(500);  // let the desktop compositor show it
    }
    ~TestWindow() {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        thread.join();
    }
    RECT inner() const { return {rect.left + 40, rect.top + 4, rect.right - 40, rect.bottom - 20}; }  // 400 x 296
};

struct Video {
    bool ok = false, audio = false;
    double seconds = 0;
    UINT32 width = 0, height = 0;
    std::vector<unsigned char> frame;  // BGRA, top down, from about half way
    const unsigned char* at(int x, int y) const { return &frame[((size_t)y * width + x) * 4]; }
};

Video decode(const fs::path& p) {
    Video v;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    {
        ComPtr<IMFAttributes> attr;
        MFCreateAttributes(&attr, 1);
        attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        ComPtr<IMFSourceReader> reader;
        if (SUCCEEDED(MFCreateSourceReaderFromURL(p.c_str(), attr.Get(), &reader))) {
            PROPVARIANT d{};
            if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &d)))
                v.seconds = d.uhVal.QuadPart / 1e7;
            ComPtr<IMFMediaType> audio, rgb, current;
            v.audio = SUCCEEDED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &audio));
            MFCreateMediaType(&rgb);
            rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
            if (SUCCEEDED(reader->SetCurrentMediaType(stream, nullptr, rgb.Get())) &&
                SUCCEEDED(reader->GetCurrentMediaType(stream, &current))) {
                MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &v.width, &v.height);
                const LONGLONG half = (LONGLONG)(v.seconds * 0.5e7);
                for (int i = 0; i < 1000; ++i) {
                    DWORD actual = 0, flags = 0;
                    LONGLONG time = 0;
                    ComPtr<IMFSample> sample;
                    if (FAILED(reader->ReadSample(stream, 0, &actual, &flags, &time, &sample)) ||
                        (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                        break;
                    if (!sample || time < half) continue;
                    ComPtr<IMFMediaBuffer> buffer;
                    ComPtr<IMF2DBuffer> flat;
                    BYTE* line = nullptr;
                    LONG pitch = 0;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && SUCCEEDED(buffer.As(&flat)) &&
                        SUCCEEDED(flat->Lock2D(&line, &pitch))) {
                        v.frame.resize((size_t)v.width * v.height * 4);
                        for (UINT32 y = 0; y < v.height; ++y)
                            memcpy(&v.frame[(size_t)y * v.width * 4], line + (LONG)y * pitch, (size_t)v.width * 4);
                        flat->Unlock2D();
                        v.ok = true;
                    } else if (buffer) {
                        BYTE* data = nullptr;
                        DWORD n = 0;
                        if (SUCCEEDED(buffer->Lock(&data, nullptr, &n)) && n >= v.width * v.height * 4) {
                            v.frame.assign(data, data + (size_t)v.width * v.height * 4);
                            buffer->Unlock();
                            v.ok = true;
                        }
                    }
                    break;
                }
            }
        }
    }
    MFShutdown();
    CoUninitialize();
    return v;
}

bool is_red(const unsigned char* p) { return p[2] > 150 && p[0] < 90 && p[1] < 90; }
bool is_blue(const unsigned char* p) { return p[0] > 150 && p[2] < 90 && p[1] < 90; }

// CI machines may have no usable desktop or encoder; on a real PC a failure to start is a failure.
bool skip_or_fail(const std::string& error) {
    if (std::getenv("CI")) {
        std::printf("  SKIP (no screen capture here): %s\n", error.c_str());
        return true;
    }
    std::printf("  %s\n", error.c_str());
    CHECK(!"screen capture did not start");
    return true;
}

fs::path scratch() {
    const fs::path dir = fs::temp_directory_path() / (L"vc_capture_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(dir);
    capture::set_output_dirs_for_tests(dir / "videos", dir / "pictures");
    return dir;
}

void cleanup(const fs::path& dir) {
    capture::set_output_dirs_for_tests({}, {});
    std::error_code ec;
    fs::remove_all(dir, ec);
}

}  // namespace

TEST(capture_names_never_overwrite) {
    const fs::path dir = scratch();
    const auto a = capture::reserve_file(dir, L"Recording x", L"mp4"), b = capture::reserve_file(dir, L"Recording x", L"mp4");
    CHECK(a.filename() == L"Recording x.mp4");
    CHECK(b.filename() == L"Recording x (2).mp4");
    cleanup(dir);
}

TEST(capture_records_a_region_that_decodes) {
    const fs::path dir = scratch();
    {
        TestWindow window;
        capture::Target target;
        std::string error;
        CHECK(capture::region_target(window.inner(), target, error));
        const auto started = capture::start_recording(target, {});  // with system audio, never the microphone
        if (!started.id) {
            skip_or_fail(started.error);
        } else {
            CHECK(capture::recording());
            CHECK(!capture::start_recording(target, {}).id);  // one at a time
            CHECK(!capture::stop_recording(started.id + 1).id);
            CHECK(capture::last_capture("recording").empty());  // the running one is not offered
            pause_ms(2500);
            const auto done = capture::stop_recording(started.id);
            CHECK(done.id == started.id && !done.path.empty());
            CHECK(!capture::recording());
            CHECK(capture::last_capture("recording") == done.path);
            const Video v = decode(done.path);
            std::printf("  video: %ux%u, %.2f s, audio %d, %llu bytes; %s\n", v.width, v.height, v.seconds, v.audio,
                        (unsigned long long)fs::file_size(done.path), started.note.c_str());
            CHECK(v.ok);
            CHECK(v.width == 400 && v.height == 296);
            CHECK(v.seconds > 1.8 && v.seconds < 4.0);
            CHECK(v.audio || !started.note.empty());
            if (v.ok && v.width == 400 && v.height == 296) {
                CHECK(is_red(v.at(200, 30)));  // where the indicator floats over the window
                CHECK(is_red(v.at(20, 100)));
                CHECK(is_blue(v.at(200, 260)));
            }
        }
    }
    cleanup(dir);
}

TEST(capture_records_a_window_until_duration_stop_button_or_close) {
    const fs::path dir = scratch();
    std::mutex mu;
    std::vector<capture::Finished> ended;
    capture::set_notify([&](const capture::Finished& f) {
        std::lock_guard<std::mutex> lk(mu);
        ended.push_back(f);
    });
    const auto wait_end = [&](size_t n) {
        for (int i = 0; i < 500; ++i) {
            {
                std::lock_guard<std::mutex> lk(mu);
                if (ended.size() >= n) return true;
            }
            pause_ms(20);
        }
        return false;
    };
    {
        auto window = std::make_unique<TestWindow>();
        capture::Target target;
        target.kind = capture::Target::Kind::Window;
        target.window = window->hwnd;
        capture::RecordOptions quiet;
        quiet.system_audio = false;

        quiet.duration_s = 1;
        const auto first = capture::start_recording(target, quiet);
        if (!first.id) {
            skip_or_fail(first.error);
        } else {
            CHECK(wait_end(1));
            const Video v = decode(ended[0].path);
            CHECK(v.ok && !v.audio);
            CHECK(v.width == TestWindow::kW && v.height == TestWindow::kH);
            CHECK(v.seconds > 0.8 && v.seconds < 2.0);
            if (v.ok && v.width == TestWindow::kW) CHECK(is_red(v.at(100, 40)) && is_blue(v.at(100, 280)));

            // The indicator's Stop button.
            quiet.duration_s = 0;
            CHECK(capture::start_recording(target, quiet).id);
            pause_ms(500);
            HWND indicator = FindWindowW(L"VoiceControllerRecording", nullptr);
            CHECK(indicator != nullptr);
            if (indicator) {
                DWORD affinity = 0;
                CHECK(GetWindowDisplayAffinity(indicator, &affinity) && affinity == 0x11);  // excluded from capture
                RECT r{};
                GetClientRect(indicator, &r);
                PostMessageW(indicator, WM_LBUTTONUP, 0, MAKELPARAM(r.right - r.right / 5, r.bottom / 2));
            }
            CHECK(wait_end(2));
            CHECK(!capture::recording());
            CHECK(ended.size() > 1 && !ended[1].path.empty() && ended[1].path != ended[0].path);

            // Closing the recorded window ends the recording with a playable file.
            CHECK(capture::start_recording(target, quiet).id);
            pause_ms(700);
            window.reset();
            CHECK(wait_end(3));
            CHECK(ended.size() > 2 && ended[2].reason == "the window was closed" && decode(ended[2].path).ok);
        }
    }
    capture::set_notify({});
    CHECK(!FindWindowW(L"VoiceControllerRecording", nullptr));
    cleanup(dir);
}

TEST(capture_shutdown_finishes_the_file) {
    const fs::path dir = scratch();
    {
        TestWindow window;
        capture::Target target;
        std::string error;
        capture::region_target(window.inner(), target, error);
        capture::RecordOptions quiet;
        quiet.system_audio = false;
        const auto started = capture::start_recording(target, quiet);
        if (!started.id) {
            skip_or_fail(started.error);
        } else {
            pause_ms(800);
            capture::shutdown();
            CHECK(!capture::recording());
            CHECK(decode(started.path).ok);
        }
    }
    cleanup(dir);
}

TEST(capture_screenshot_of_own_window) {
    const fs::path dir = scratch();
    {
        TestWindow window;
        capture::Target target;
        std::string error;
        CHECK(capture::region_target(window.inner(), target, error));
        const auto shot = capture::screenshot(target, false);
        if (shot.path.empty()) {
            skip_or_fail(shot.error);
        } else {
            CHECK(shot.width == 400 && shot.height == 296 && !shot.copied);
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            {
                ComPtr<IWICImagingFactory> f;
                ComPtr<IWICBitmapDecoder> dec;
                ComPtr<IWICBitmapFrameDecode> frame;
                ComPtr<IWICFormatConverter> conv;
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
                UINT w = 0, h = 0;
                std::vector<unsigned char> px;
                if (f && SUCCEEDED(f->CreateDecoderFromFilename(shot.path.c_str(), nullptr, GENERIC_READ,
                                                                WICDecodeMetadataCacheOnDemand, &dec)) &&
                    SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                               WICBitmapPaletteTypeCustom))) {
                    conv->GetSize(&w, &h);
                    px.resize((size_t)w * h * 4);
                    conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data());
                }
                CHECK(w == 400 && h == 296);
                if (w == 400 && h == 296) {
                    CHECK(is_red(&px[(30 * 400 + 200) * 4]));
                    CHECK(is_blue(&px[(260 * 400 + 200) * 4]));
                }
            }
            CoUninitialize();
            CHECK(capture::last_capture("screenshot") == shot.path);
            CHECK(capture::last_capture("any") == shot.path);
        }
    }
    cleanup(dir);
}

// Drives the region overlay with messages to it; the mouse is not touched.
TEST(capture_region_selection) {
    if (std::getenv("CI")) return;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT got{};
    bool ok = false;
    std::thread selecting([&] { ok = capture::select_region(nullptr, got); });
    HWND h = nullptr;
    for (int i = 0; i < 200 && !(h = FindWindowW(L"VoiceControllerSelect", nullptr)); ++i) pause_ms(10);
    CHECK(h != nullptr);
    if (h) {
        PostMessageW(h, WM_LBUTTONDOWN, 0, MAKELPARAM(300, 200));
        PostMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(500, 350));
        PostMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(700, 500));
    }
    selecting.join();
    CHECK(ok);
    CHECK(got.right - got.left == 400 && got.bottom - got.top == 300);
    CHECK(got.left == GetSystemMetrics(SM_XVIRTUALSCREEN) + 300);

    std::atomic<bool> cancel{true};
    CHECK(!capture::select_region(&cancel, got));
}
