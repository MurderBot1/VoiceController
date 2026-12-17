#include "audio/recorder.h"

#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>

#include "util.h"

namespace vc {
namespace {
template <class T> void safe_release(T*& p) { if (p) { p->Release(); p = nullptr; } }
}

bool Recorder::start(std::string* error) {
    if (recording_) return true;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        samples_.clear();
    }
    level_ = 0.f;
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::promise<std::string> ready;
    auto fut = ready.get_future();
    thread_ = std::thread([this, &ready] { run(&ready); });
    std::string err = fut.get();
    if (!err.empty()) {
        if (thread_.joinable()) thread_.join();
        CloseHandle((HANDLE)stop_event_);
        stop_event_ = nullptr;
        if (error) *error = err;
        return false;
    }
    recording_ = true;
    return true;
}

std::vector<float> Recorder::stop() {
    if (!recording_ && !thread_.joinable()) return {};
    stop_ = true;
    if (stop_event_) SetEvent((HANDLE)stop_event_);
    if (thread_.joinable()) thread_.join();
    if (stop_event_) { CloseHandle((HANDLE)stop_event_); stop_event_ = nullptr; }
    recording_ = false;
    level_ = 0.f;
    std::lock_guard<std::mutex> lk(mu_);
    return std::move(samples_);
}

void Recorder::run(void* promise_ptr) {
    auto* promise = static_cast<std::promise<std::string>*>(promise_ptr);
    bool promised = false;
    auto fail = [&](const std::string& m) {
        if (!promised) { promise->set_value(m); promised = true; }
    };

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool co_init = SUCCEEDED(hr);
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    do {
        hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        if (FAILED(hr)) { fail("Audio subsystem unavailable"); break; }
        hr = en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev);
        if (FAILED(hr)) { fail("No microphone found"); break; }
        hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client);
        if (FAILED(hr)) { fail("Cannot open microphone (is access blocked in Windows privacy settings?)"); break; }

        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 1;
        fmt.nSamplesPerSec = kSampleRate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 2;
        fmt.nAvgBytesPerSec = kSampleRate * 2;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                1000000, 0, &fmt, nullptr);
        if (FAILED(hr)) { fail("Microphone format not supported"); break; }
        client->SetEventHandle(ev);
        hr = client->GetService(IID_PPV_ARGS(&capture));
        if (FAILED(hr)) { fail("Cannot start microphone capture"); break; }
        hr = client->Start();
        if (FAILED(hr)) { fail("Cannot start microphone capture"); break; }
        fail("");  // success: unblocks start()

        HANDLE waits[2] = {ev, (HANDLE)stop_event_};
        float smooth = 0.f;
        for (;;) {
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, 200);
            bool stopping = (w == WAIT_OBJECT_0 + 1) || stop_.load();
            // Drain whatever is available (also once more after stop was requested).
            for (;;) {
                UINT32 frames = 0;
                if (FAILED(capture->GetNextPacketSize(&frames)) || frames == 0) break;
                BYTE* data = nullptr;
                DWORD flags = 0;
                if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                std::vector<float> chunk(frames);
                double sum = 0;
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                    const int16_t* s = reinterpret_cast<const int16_t*>(data);
                    for (UINT32 i = 0; i < frames; ++i) {
                        chunk[i] = s[i] / 32768.f;
                        sum += (double)chunk[i] * chunk[i];
                    }
                }
                capture->ReleaseBuffer(frames);
                if (frames) {
                    float rms = (float)std::sqrt(sum / frames);
                    float db = rms > 1e-6f ? 20.f * std::log10(rms) : -120.f;
                    float target = std::clamp((db + 55.f) / 45.f, 0.f, 1.f);
                    smooth = target > smooth ? target : smooth * 0.85f + target * 0.15f;
                    level_ = smooth;
                }
                std::lock_guard<std::mutex> lk(mu_);
                samples_.insert(samples_.end(), chunk.begin(), chunk.end());
            }
            if (stopping) break;
        }
        client->Stop();
    } while (false);

    fail("Unknown audio error");  // no-op if already fulfilled
    safe_release(capture);
    safe_release(client);
    safe_release(dev);
    safe_release(en);
    CloseHandle(ev);
    if (co_init) CoUninitialize();
}

bool write_wav16(const std::wstring& path, const std::vector<float>& samples, int rate) {
    std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    uint32_t data_bytes = (uint32_t)(samples.size() * 2);
    auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    auto w16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4); w32(36 + data_bytes); f.write("WAVEfmt ", 8);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    f.write("data", 4); w32(data_bytes);
    for (float s : samples) {
        int16_t v = (int16_t)std::clamp((int)std::lround(s * 32767.f), -32768, 32767);
        f.write((const char*)&v, 2);
    }
    return (bool)f;
}

}  // namespace vc
