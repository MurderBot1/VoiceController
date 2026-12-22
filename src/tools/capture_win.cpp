// Capture and encoding, with OS APIs only: nothing here starts another program.
#include "tools/capture_win.h"

#include <audioclient.h>
#include <codecapi.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "tools/screen.h"
#include "tools/win_util.h"
#include "util.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "dwmapi.lib")

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace vc::capture {
namespace fs = std::filesystem;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;
using Microsoft::WRL::ComPtr;

namespace {

struct DpiScope {
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (old) SetThreadDpiAwarenessContext(old); }
};

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

// ---------------------------------------------------------------------------------------------------- targets

struct MonitorRect { HMONITOR h; RECT r; bool primary; };

std::vector<MonitorRect> monitors() {
    std::vector<MonitorRect> out;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
            MONITORINFO mi{sizeof(mi), {}, {}, 0};
            if (GetMonitorInfoW(h, &mi))
                reinterpret_cast<std::vector<MonitorRect>*>(p)->push_back({h, mi.rcMonitor, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    std::sort(out.begin(), out.end(), [](const MonitorRect& a, const MonitorRect& b) {
        return a.r.left != b.r.left ? a.r.left < b.r.left : a.r.top < b.r.top;
    });
    return out;
}

bool is_desktop(HWND h) {
    wchar_t cls[64] = {};
    if (!h) return true;
    GetClassNameW(h, cls, 64);
    return !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd");
}

// The app's HUD cards must not end up in the picture (the recording indicator excludes itself).
void hide_hud_from_capture(bool hide) {
    EnumWindows(
        [](HWND h, LPARAM p) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            wchar_t cls[64] = {};
            if (pid == GetCurrentProcessId() && GetClassNameW(h, cls, 64) && !wcscmp(cls, L"VoiceControllerOverlay"))
                SetWindowDisplayAffinity(h, p ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
            return TRUE;
        },
        hide);
}

// ---------------------------------------------------------------------------------------------------- frames

struct Image {
    int width = 0, height = 0;
    std::vector<unsigned char> bgra;  // top-down
};

// Windows.Graphics.Capture of one monitor or window. Lives on one (multithreaded apartment) thread.
class Grabber {
public:
    bool open(const Target& t, std::string& error) {
        try {
            if (!wgc::GraphicsCaptureSession::IsSupported()) { error = "screen capture needs Windows 10 version 1903 or later"; return false; }
            UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
            HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                                           &device_, nullptr, &context_);
            if (FAILED(hr))
                hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                                       &device_, nullptr, &context_);
            if (FAILED(hr)) { error = hr_text("Direct3D", hr); return false; }
            ComPtr<IDXGIDevice> dxgi;
            device_.As(&dxgi);
            winrt::com_ptr<::IInspectable> inspectable;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
            winrt_device_ = inspectable.as<wgd::Direct3D11::IDirect3DDevice>();

            auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
            const auto iid = winrt::guid_of<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem>();
            if (t.kind == Target::Kind::Window)
                winrt::check_hresult(interop->CreateForWindow(t.window, iid, winrt::put_abi(item_)));
            else
                winrt::check_hresult(interop->CreateForMonitor(t.monitor, iid, winrt::put_abi(item_)));
            size_ = item_.Size();
            pool_ = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
                winrt_device_, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size_);
            session_ = pool_.CreateCaptureSession(item_);
            try { session_.IsBorderRequired(false); } catch (const winrt::hresult_error&) {}  // Windows 11 only
            session_.StartCapture();
            return true;
        } catch (const winrt::hresult_error& e) {
            error = "screen capture failed: " + winrt::to_string(e.message());
            return false;
        }
    }

    // Takes the newest frame, if there is one. A still screen delivers none.
    bool poll(Image& out) {
        try {
            wgc::Direct3D11CaptureFrame frame{nullptr};
            while (auto next = pool_.TryGetNextFrame()) {
                if (frame) frame.Close();
                frame = next;
            }
            if (!frame) return false;
            const auto content = frame.ContentSize();
            auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            ComPtr<ID3D11Texture2D> texture;
            winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&texture)));
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            if (!staging_ || desc.Width != staging_w_ || desc.Height != staging_h_) {
                D3D11_TEXTURE2D_DESC s = desc;
                s.Usage = D3D11_USAGE_STAGING;
                s.BindFlags = 0;
                s.MiscFlags = 0;
                s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                staging_.Reset();
                winrt::check_hresult(device_->CreateTexture2D(&s, nullptr, &staging_));
                staging_w_ = desc.Width;
                staging_h_ = desc.Height;
            }
            context_->CopyResource(staging_.Get(), texture.Get());
            D3D11_MAPPED_SUBRESOURCE map{};
            winrt::check_hresult(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &map));
            out.width = std::min<int>(content.Width, (int)desc.Width);
            out.height = std::min<int>(content.Height, (int)desc.Height);
            out.bgra.resize((size_t)out.width * out.height * 4);
            for (int y = 0; y < out.height; ++y)
                std::memcpy(&out.bgra[(size_t)y * out.width * 4], (const unsigned char*)map.pData + (size_t)y * map.RowPitch,
                            (size_t)out.width * 4);
            context_->Unmap(staging_.Get(), 0);
            frame.Close();
            if (content.Width != size_.Width || content.Height != size_.Height) {  // the window was resized
                size_ = content;
                pool_.Recreate(winrt_device_, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size_);
            }
            return true;
        } catch (const winrt::hresult_error& e) {
            log("capture frame: %s", winrt::to_string(e.message()).c_str());
            return false;
        }
    }

    bool first_frame(Image& out, int timeout_ms) {
        for (int waited = 0; waited <= timeout_ms; waited += 10) {
            if (poll(out)) return true;
            Sleep(10);
        }
        return false;
    }

    ~Grabber() {
        try {
            if (session_) session_.Close();
            if (pool_) pool_.Close();
        } catch (const winrt::hresult_error&) {
        }
    }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Texture2D> staging_;
    UINT staging_w_ = 0, staging_h_ = 0;
    wgd::Direct3D11::IDirect3DDevice winrt_device_{nullptr};
    wgc::GraphicsCaptureItem item_{nullptr};
    wgc::Direct3D11CaptureFramePool pool_{nullptr};
    wgc::GraphicsCaptureSession session_{nullptr};
    winrt::Windows::Graphics::SizeInt32 size_{};
};

// The part of a frame that is wanted: the region on its monitor, or all of it.
RECT crop_of(const Target& t, const Image& frame) {
    if (t.kind != Target::Kind::Region) return {0, 0, frame.width, frame.height};
    MONITORINFO mi{sizeof(mi), {}, {}, 0};
    GetMonitorInfoW(t.monitor, &mi);
    return {t.region.left - mi.rcMonitor.left, t.region.top - mi.rcMonitor.top, t.region.right - mi.rcMonitor.left,
            t.region.bottom - mi.rcMonitor.top};
}

// Copies `crop` of the frame into a w x h picture, scaled by `scale`; what the frame does not cover stays black.
void compose(const Image& frame, const RECT& crop, double scale, int w, int h, std::vector<unsigned char>& out) {
    out.assign((size_t)w * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        const int sy = crop.top + (scale == 1.0 ? y : (int)(y / scale));
        if (sy < 0 || sy >= frame.height) continue;
        const unsigned char* src = &frame.bgra[(size_t)sy * frame.width * 4];
        unsigned char* dst = &out[(size_t)y * w * 4];
        if (scale == 1.0) {
            const int n = std::min<int>(w, frame.width - crop.left);
            if (n > 0) std::memcpy(dst, src + (size_t)crop.left * 4, (size_t)n * 4);
        } else {
            for (int x = 0; x < w; ++x) {
                const int sx = crop.left + (int)(x / scale);
                if (sx >= 0 && sx < frame.width) std::memcpy(dst + (size_t)x * 4, src + (size_t)sx * 4, 4);
            }
        }
    }
    for (size_t i = 3; i < out.size(); i += 4) out[i] = 255;
}

// ---------------------------------------------------------------------------------------------------- audio

constexpr int kRate = 48000, kChannels = 2;

// One WASAPI stream (what the speakers play, or the microphone) as 48 kHz stereo 16 bit.
class AudioIn {
public:
    bool open(bool loopback, std::string& error) {
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        if (SUCCEEDED(hr)) hr = en->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &dev);
        if (SUCCEEDED(hr)) hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_);
        WAVEFORMATEX f{WAVE_FORMAT_PCM, kChannels, kRate, kRate * kChannels * 2, kChannels * 2, 16, 0};
        const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
                            (loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
        if (SUCCEEDED(hr)) hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 10'000'000, 0, &f, nullptr);
        if (SUCCEEDED(hr)) hr = client_->GetService(IID_PPV_ARGS(&capture_));
        if (SUCCEEDED(hr)) hr = client_->Start();
        if (FAILED(hr)) {
            error = hr_text(loopback ? "system audio" : "the microphone", hr);
            client_.Reset();
            return false;
        }
        return true;
    }

    void drain() {
        if (!capture_) return;
        UINT32 packet = 0;
        while (SUCCEEDED(capture_->GetNextPacketSize(&packet)) && packet) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(capture_->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
            const auto* s = reinterpret_cast<const short*>(data);
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) queue.insert(queue.end(), (size_t)frames * kChannels, 0);
            else queue.insert(queue.end(), s, s + (size_t)frames * kChannels);
            capture_->ReleaseBuffer(frames);
        }
        // Device clocks drift from ours: never let one stream fall more than a second behind.
        const size_t limit = (size_t)kRate * kChannels;
        if (queue.size() > limit) queue.erase(queue.begin(), queue.end() - limit / 3);
    }

    std::deque<short> queue;

private:
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioCaptureClient> capture_;
};

// ---------------------------------------------------------------------------------------------------- MP4

constexpr int kFps = 30;
constexpr LONGLONG kSecond = 10'000'000;  // Media Foundation time units

class Mp4Writer {
public:
    ~Mp4Writer() { finalize(); }  // also when an exception ends the recording: the file stays playable
    bool open(const fs::path& path, int w, int h, bool audio, std::string& error) {
        // Hardware encoders are preferred; some drivers refuse certain sizes, then the software one is used.
        for (BOOL hardware : {TRUE, FALSE}) {
            HRESULT hr = create(path, w, h, audio, hardware);
            if (SUCCEEDED(hr)) return true;
            error = hr_text("the video encoder", hr);
            writer_.Reset();
        }
        return false;
    }

    HRESULT video(const std::vector<unsigned char>& bgra, LONGLONG time, LONGLONG duration) {
        return write(video_, bgra.data(), (DWORD)bgra.size(), time, duration);
    }
    HRESULT audio(const std::vector<short>& pcm, LONGLONG time) {
        const LONGLONG frames = (LONGLONG)pcm.size() / kChannels;
        return write(audio_, reinterpret_cast<const unsigned char*>(pcm.data()), (DWORD)(pcm.size() * 2), time,
                     frames * kSecond / kRate);
    }
    HRESULT finalize() {
        if (!writer_) return S_OK;
        const HRESULT hr = writer_->Finalize();
        writer_.Reset();
        return hr;
    }

private:
    HRESULT create(const fs::path& path, int w, int h, bool audio, BOOL hardware) {
        ComPtr<IMFAttributes> attr;
        HRESULT hr = MFCreateAttributes(&attr, 3);
        if (FAILED(hr)) return hr;
        attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware);
        attr->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);  // the recorder paces itself by the clock
        attr->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
        hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attr.Get(), &writer_);
        if (FAILED(hr)) return hr;

        const UINT32 bitrate = (UINT32)std::clamp((long long)w * h * kFps / 10, 2'000'000LL, 20'000'000LL);
        auto video_type = [&](const GUID& subtype, ComPtr<IMFMediaType>& t) {
            MFCreateMediaType(&t);
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            t->SetGUID(MF_MT_SUBTYPE, subtype);
            t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h);
            MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, kFps, 1);
            MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        };
        ComPtr<IMFMediaType> out, in;
        video_type(MFVideoFormat_H264, out);
        out->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        hr = writer_->AddStream(out.Get(), &video_);
        if (FAILED(hr)) return hr;
        video_type(MFVideoFormat_RGB32, in);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)(w * 4));  // positive: rows run top down
        hr = writer_->SetInputMediaType(video_, in.Get(), nullptr);
        if (FAILED(hr)) return hr;

        if (audio) {
            auto audio_type = [](const GUID& subtype, ComPtr<IMFMediaType>& t) {
                MFCreateMediaType(&t);
                t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                t->SetGUID(MF_MT_SUBTYPE, subtype);
                t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
                t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
            };
            ComPtr<IMFMediaType> aout, ain;
            audio_type(MFAudioFormat_AAC, aout);
            aout->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
            hr = writer_->AddStream(aout.Get(), &audio_);
            if (FAILED(hr)) return hr;
            audio_type(MFAudioFormat_PCM, ain);
            ain->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kChannels * 2);
            ain->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * kChannels * 2);
            hr = writer_->SetInputMediaType(audio_, ain.Get(), nullptr);
            if (FAILED(hr)) return hr;
        }
        return writer_->BeginWriting();
    }

    HRESULT write(DWORD stream, const unsigned char* data, DWORD bytes, LONGLONG time, LONGLONG duration) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* p = nullptr;
        HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
        if (SUCCEEDED(hr)) hr = buffer->Lock(&p, nullptr, nullptr);
        if (FAILED(hr)) return hr;
        std::memcpy(p, data, bytes);
        buffer->Unlock();
        buffer->SetCurrentLength(bytes);
        hr = MFCreateSample(&sample);
        if (FAILED(hr)) return hr;
        sample->AddBuffer(buffer.Get());
        sample->SetSampleTime(time);
        sample->SetSampleDuration(duration);
        return writer_->WriteSample(stream, sample.Get());
    }

    ComPtr<IMFSinkWriter> writer_;
    DWORD video_ = 0, audio_ = 0;
};

// Windows N editions ship without Media Foundation; the DLLs are delay-loaded so the app still starts there.
bool media_foundation_present() {
    return LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) &&
           LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

// ---------------------------------------------------------------------------------------------------- files

std::mutex g_dir_mu;
fs::path g_videos, g_pictures;  // test overrides

fs::path output_dir(bool video) {
    {
        std::lock_guard<std::mutex> lk(g_dir_mu);
        const fs::path& o = video ? g_videos : g_pictures;
        if (!o.empty()) return o;
    }
    PWSTR p = nullptr;
    fs::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(video ? FOLDERID_Videos : FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &p))) base = p;
    CoTaskMemFree(p);
    return base.empty() ? app_dir() / (video ? L"Videos" : L"Pictures") : base / L"VoiceController";
}

std::wstring stamped(const wchar_t* kind) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t buf[64];
    swprintf_s(buf, L"%s %04d-%02d-%02d %02d-%02d-%02d", kind, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

bool copy_image(const Image& img, const std::vector<unsigned char>& png) {
    HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!owner) return false;
    bool ok = false, open = false;
    for (int i = 0; i < 20 && !(open = OpenClipboard(owner) != FALSE); ++i) Sleep(25);
    if (open) {
        EmptyClipboard();
        auto put = [](UINT format, const void* a, size_t an, const void* b, size_t bn) {
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, an + bn);
            if (!g) return false;
            auto* p = static_cast<unsigned char*>(GlobalLock(g));
            std::memcpy(p, a, an);
            if (bn) std::memcpy(p + an, b, bn);
            GlobalUnlock(g);
            if (SetClipboardData(format, g)) return true;
            GlobalFree(g);
            return false;
        };
        BITMAPINFOHEADER h{};
        h.biSize = sizeof(h);
        h.biWidth = img.width;
        h.biHeight = img.height;  // clipboard bitmaps are bottom up
        h.biPlanes = 1;
        h.biBitCount = 32;
        std::vector<unsigned char> flipped(img.bgra.size());
        const size_t row = (size_t)img.width * 4;
        for (int y = 0; y < img.height; ++y)
            std::memcpy(&flipped[(size_t)y * row], &img.bgra[(size_t)(img.height - 1 - y) * row], row);
        ok = put(CF_DIB, &h, sizeof(h), flipped.data(), flipped.size());
        if (const UINT png_format = RegisterClipboardFormatW(L"PNG")) put(png_format, png.data(), png.size(), nullptr, 0);
        CloseClipboard();
    }
    DestroyWindow(owner);
    return ok;
}

// ---------------------------------------------------------------------------------------------------- recording

struct Session {
    int id = 0;
    std::atomic<bool> stop{false};
    bool quiet = false;    // the caller of stop/shutdown reports the result itself
    bool started = false;  // start_recording has its answer
    bool done = false;     // the file is complete
    Started start;
    Finished result;
};

std::mutex g_mu;
std::condition_variable g_cv;
std::shared_ptr<Session> g_session;
std::function<void(const Finished&)> g_notify;
int g_next_id = 0;

void report_started(const std::shared_ptr<Session>& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    s->started = true;
    g_cv.notify_all();
}

void record(const std::shared_ptr<Session>& s, const Target& target, const RecordOptions& options) {
    DpiScope dpi;
    Grabber grab;
    Image frame;
    std::string error;
    if (target.kind == Target::Kind::Window && (!IsWindow(target.window) || IsIconic(target.window))) {
        s->start.error = "the window is minimized or closed";
        return;
    }
    hide_hud_from_capture(true);
    if (!grab.open(target, error) || !grab.first_frame(frame, 3000)) {
        s->start.error = error.empty() ? "no picture arrived from the screen" : error;
        return;
    }
    const RECT crop = crop_of(target, frame);
    const int cw = crop.right - crop.left, ch = crop.bottom - crop.top;
    // H.264 needs even sizes and the Windows encoder stops at 4096x2304.
    const double scale = std::min({1.0, 4096.0 / std::max(cw, 1), 2304.0 / std::max(ch, 1)});
    const int w = (int)(cw * scale) & ~1, h = (int)(ch * scale) & ~1;
    if (w < 64 || h < 64) { s->start.error = "the area is too small to record (at least 64 x 64 pixels)"; return; }

    std::unique_ptr<AudioIn> speakers, mic;
    auto open_audio = [&](std::unique_ptr<AudioIn>& in, bool loopback) {
        in = std::make_unique<AudioIn>();
        std::string why;
        if (in->open(loopback, why)) return;
        in.reset();
        s->start.note += (s->start.note.empty() ? "" : "; ") + why;
    };
    if (options.system_audio) open_audio(speakers, true);
    if (options.microphone) open_audio(mic, false);
    const bool with_audio = speakers || mic;

    s->start.path = reserve_file(output_dir(true), stamped(L"Recording"), L"mp4");
    if (s->start.path.empty()) { s->start.error = "could not create a file in " + narrow(output_dir(true).wstring()); return; }
    Mp4Writer writer;
    if (!writer.open(s->start.path, w, h, with_audio, error)) {
        s->start.error = error;
        std::error_code ec;
        fs::remove(s->start.path, ec);
        return;
    }

    HMONITOR on = target.monitor ? target.monitor : MonitorFromWindow(target.window, MONITOR_DEFAULTTONEAREST);
    Indicator indicator(on, [s] { s->stop = true; });
    s->start.id = s->id;
    report_started(s);

    const int limit = options.duration_s > 0 ? std::min(options.duration_s, kAbsoluteMaxSeconds) : kDefaultMaxSeconds;
    std::vector<unsigned char> picture;
    compose(frame, crop, scale, w, h, picture);
    std::string reason;
    LONGLONG audio_frames = 0, video_end = 0, next_disk_check = 0;
    const auto begin = std::chrono::steady_clock::now();
    const auto elapsed = [&] {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begin).count() / 100;
    };
    // Writes the mixed audio up to `until` (silence where a stream had nothing, e.g. while nothing is playing).
    auto mix = [&](LONGLONG until) -> HRESULT {
        const LONGLONG due = until * kRate / kSecond;
        while (with_audio && audio_frames < due) {
            const int n = (int)std::min<LONGLONG>(due - audio_frames, kRate / 10);
            std::vector<short> pcm((size_t)n * kChannels);
            for (auto& out : pcm) {
                int v = 0;
                for (AudioIn* in : {speakers.get(), mic.get()}) {
                    if (!in || in->queue.empty()) continue;
                    v += in->queue.front();
                    in->queue.pop_front();
                }
                out = (short)std::clamp(v, -32768, 32767);
            }
            const HRESULT hr = writer.audio(pcm, audio_frames * kSecond / kRate);
            if (FAILED(hr)) return hr;
            audio_frames += n;
        }
        return S_OK;
    };

    for (LONGLONG tick = 0;;) {
        const LONGLONG now = elapsed();
        if (grab.poll(frame)) compose(frame, crop, scale, w, h, picture);
        const LONGLONG t = std::min<LONGLONG>(now, (LONGLONG)limit * kSecond);
        HRESULT hr = writer.video(picture, t, kSecond / kFps);
        video_end = t + kSecond / kFps;
        if (speakers) speakers->drain();
        if (mic) mic->drain();
        if (SUCCEEDED(hr)) hr = mix(t - kSecond / 10);  // a little behind, so the streams have delivered
        if (FAILED(hr)) { reason = hr_text("writing the video", hr); break; }
        if (s->stop) break;
        if (now >= (LONGLONG)limit * kSecond) {
            reason = options.duration_s > 0 ? "" : "stopped at the " + std::to_string(limit / 60) + " minute safety limit";
            break;
        }
        if (target.kind == Target::Kind::Window && !IsWindow(target.window)) { reason = "the window was closed"; break; }
        if (now >= next_disk_check) {
            next_disk_check = now + 5 * kSecond;
            ULARGE_INTEGER free{};
            if (GetDiskFreeSpaceExW(s->start.path.parent_path().c_str(), &free, nullptr, nullptr) && free.QuadPart < 500ull << 20) {
                reason = "stopped: the disk is almost full";
                break;
            }
        }
        // The next frame time that has not passed yet (frames are dropped, not queued up, when encoding is slow).
        tick = std::max(tick + 1, elapsed() * kFps / kSecond + 1);
        std::this_thread::sleep_until(begin + std::chrono::nanoseconds(tick * 1'000'000'000 / kFps));
    }
    mix(video_end);
    const HRESULT hr = writer.finalize();
    s->result.seconds = (double)video_end / kSecond;
    s->result.reason = reason;
    if (SUCCEEDED(hr)) {
        s->result.path = s->start.path;
    } else {
        s->result.reason = hr_text("finishing the file", hr);
        std::error_code ec;
        fs::remove(s->start.path, ec);
    }
}

void record_thread(std::shared_ptr<Session> s, Target target, RecordOptions options) {
    const bool apartment = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    const bool mf = media_foundation_present() && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    if (!mf) {
        s->start.error = "Media Foundation is not available (Windows N editions need the Media Feature Pack)";
    } else {
        try {
            record(s, target, options);
        } catch (const winrt::hresult_error& e) {
            s->result.reason = s->start.error = winrt::to_string(e.message());
        } catch (const std::exception& e) {
            s->result.reason = s->start.error = e.what();
        }
        MFShutdown();
    }
    hide_hud_from_capture(false);
    winrt::clear_factory_cache();
    if (apartment) CoUninitialize();

    std::function<void(const Finished&)> notify;
    Finished result;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        s->result.id = s->id;
        // A recording that started and then failed with an exception still has its (unfinished) file to report.
        if (s->start.id && !s->quiet) notify = g_notify;
        result = s->result;
        s->started = s->done = true;
        g_cv.notify_all();
    }
    if (!result.path.empty()) log("recording saved: %.1f s", result.seconds);
    if (notify) notify(result);
}

// Finishes the file if the process exits while recording.
struct ShutdownAtExit { ~ShutdownAtExit() { shutdown(); } } g_shutdown_at_exit;

}  // namespace

bool region_target(const RECT& r, Target& out, std::string& error) {
    DpiScope dpi;
    long long best = 0;
    for (auto& m : monitors()) {
        RECT i{};
        if (!IntersectRect(&i, &r, &m.r)) continue;
        const long long area = (long long)(i.right - i.left) * (i.bottom - i.top);
        if (area <= best) continue;
        best = area;
        out.monitor = m.h;
        out.region = i;
    }
    if (!best || out.region.right - out.region.left < 8 || out.region.bottom - out.region.top < 8) {
        error = "the region is empty or off screen";
        return false;
    }
    out.kind = Target::Kind::Region;
    out.label = "the selected region";
    return true;
}

bool resolve_target(const TargetRequest& r, const std::atomic<bool>* cancel, Target& out, std::string& error) {
    DpiScope dpi;
    if (r.target == "region") {
        RECT rect{};
        if (!select_region(cancel, rect)) { error = "no region was selected"; return false; }
        DwmFlush();  // the selection overlay has left the screen
        return region_target(rect, out, error);
    }
    if (r.target == "window" || (!r.window.empty() && r.target != "monitor")) {
        HWND h = nullptr;
        std::string title;
        if (r.window.empty()) {
            h = GetForegroundWindow();
            if (is_desktop(h)) { error = "there is no active window"; return false; }
        } else {
            h = tools::find_window(r.window).hwnd;
            if (!h) { error = "no window matching \"" + r.window + "\""; return false; }
        }
        title = tools::clip(tools::window_title(h), 60);
        if (IsIconic(h)) { error = "the window \"" + title + "\" is minimized"; return false; }
        out.kind = Target::Kind::Window;
        out.window = h;
        out.label = "window \"" + title + "\"";
        return true;
    }
    const auto all = monitors();
    if (all.empty()) { error = "no monitor found"; return false; }
    const HMONITOR active = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    int current = 0, primary = 0;
    for (int i = 0; i < (int)all.size(); ++i) {
        if (all[i].h == active) current = i;
        if (all[i].primary) primary = i;
    }
    const int n = (int)all.size();
    const std::string& m = r.monitor;
    int pick = -1;
    if (m.empty() || m == "current") pick = current;
    else if (m == "primary" || m == "main") pick = primary;
    else if (m == "left") pick = 0;
    else if (m == "right") pick = n - 1;
    else if (m == "middle") pick = n >= 3 ? n / 2 : -1;
    else if (m == "other" || m == "next") pick = n > 1 ? (current + 1) % n : -1;
    else if (m.size() <= 2 && std::all_of(m.begin(), m.end(), [](unsigned char c) { return isdigit(c) != 0; }))
        pick = std::stoi(m) - 1;
    if (pick < 0 || pick >= n) {
        error = "there is no monitor '" + m + "' (" + std::to_string(n) + " connected)";
        return false;
    }
    out.kind = Target::Kind::Monitor;
    out.monitor = all[pick].h;
    out.label = n > 1 ? "monitor " + std::to_string(pick + 1) : "the screen";
    return true;
}

fs::path reserve_file(const fs::path& dir, const std::wstring& stem, const std::wstring& ext) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (int i = 1; i < 1000; ++i) {
        fs::path p = dir / (stem + (i > 1 ? L" (" + std::to_wstring(i) + L")" : L"") + L"." + ext);
        HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            CloseHandle(f);
            return p;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) break;
    }
    return {};
}

Shot screenshot(const Target& t, bool copy_to_clipboard) {
    Shot shot;
    Image picture;
    std::vector<unsigned char> png;
    // Own thread: the capture APIs need a multithreaded apartment, whatever the caller's is.
    std::thread([&] {
        const bool apartment = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        {
            DpiScope dpi;
            hide_hud_from_capture(true);
            DwmFlush();
            Grabber grab;
            Image frame;
            if (t.kind == Target::Kind::Window && (!IsWindow(t.window) || IsIconic(t.window))) {
                shot.error = "the window is minimized or closed";
            } else if (grab.open(t, shot.error) && grab.first_frame(frame, 3000)) {
                const RECT crop = crop_of(t, frame);
                picture.width = crop.right - crop.left;
                picture.height = crop.bottom - crop.top;
                if (picture.width > 0 && picture.height > 0) compose(frame, crop, 1.0, picture.width, picture.height, picture.bgra);
                tools::screen::Capture c;
                c.width = picture.width;
                c.height = picture.height;
                c.bgra = picture.bgra;
                if (!tools::screen::encode_png(c, png)) shot.error = "could not encode the picture";
            } else if (shot.error.empty()) {
                shot.error = "no picture arrived from the screen";
            }
            if (!recording()) hide_hud_from_capture(false);
        }
        winrt::clear_factory_cache();
        if (apartment) CoUninitialize();
    }).join();
    if (png.empty()) return shot;

    const fs::path path = reserve_file(output_dir(false), stamped(L"Screenshot"), L"png");
    if (!path.empty()) {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        if (f != INVALID_HANDLE_VALUE) {
            if (WriteFile(f, png.data(), (DWORD)png.size(), &written, nullptr) && written == png.size()) shot.path = path;
            CloseHandle(f);
        }
        if (shot.path.empty()) DeleteFileW(path.c_str());
    }
    if (shot.path.empty()) {
        shot.error = "could not write to " + narrow(output_dir(false).wstring());
        return shot;
    }
    shot.width = picture.width;
    shot.height = picture.height;
    if (copy_to_clipboard) shot.copied = copy_image(picture, png);
    return shot;
}

Started start_recording(const Target& t, const RecordOptions& o) {
    std::unique_lock<std::mutex> lk(g_mu);
    if (g_session && !g_session->done) {
        Started busy;
        busy.error = "already recording; say \"stop recording\" first";
        return busy;
    }
    auto s = std::make_shared<Session>();
    s->id = ++g_next_id;
    g_session = s;
    std::thread(record_thread, s, t, o).detach();
    g_cv.wait(lk, [&] { return s->started; });
    Started out = s->start;
    if (!out.id && out.error.empty()) out.error = "the recording could not be started";
    return out;
}

Finished stop_recording(int id) {
    std::unique_lock<std::mutex> lk(g_mu);
    auto s = g_session;
    if (!s || s->done || (id && s->id != id)) return {};
    s->quiet = true;
    s->stop = true;
    g_cv.wait(lk, [&] { return s->done; });
    return s->result;
}

bool recording() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_session && !g_session->done;
}

void set_notify(std::function<void(const Finished&)> fn) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_notify = std::move(fn);
}

void shutdown() {
    set_notify({});
    stop_recording(0);
}

fs::path last_capture(const std::string& kind) {
    fs::path best, busy;
    fs::file_time_type when{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_session && !g_session->done) busy = g_session->start.path;
    }
    auto scan = [&](bool video) {
        std::error_code ec;
        const wchar_t* ext = video ? L".mp4" : L".png";
        const wchar_t* prefix = video ? L"Recording " : L"Screenshot ";
        for (auto it = fs::directory_iterator(output_dir(video), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const fs::path p = it->path();
            if (p.extension() != ext || p.filename().wstring().rfind(prefix, 0) != 0 || p == busy) continue;
            const auto t = it->last_write_time(ec);
            if (best.empty() || t > when) { best = p; when = t; }
        }
    };
    if (kind != "screenshot") scan(true);
    if (kind != "recording") scan(false);
    return best;
}

void set_output_dirs_for_tests(const fs::path& videos, const fs::path& pictures) {
    std::lock_guard<std::mutex> lk(g_dir_mu);
    g_videos = videos;
    g_pictures = pictures;
}

}  // namespace vc::capture
