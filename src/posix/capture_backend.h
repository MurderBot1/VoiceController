#pragma once
// What capture_unix.cpp (the shared half of screenshots, screen recording and screen reading) needs from macOS
// (src/mac/capture_mac.mm) and Linux (src/linux/capture_*.cpp). "Desktop coordinates" are the ones the pointer uses:
// pixels on X11, points on macOS. Pictures are top-down BGRA.
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "tools/screen_text.h"

namespace vc::capture::posix {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

struct Image {
    int width = 0, height = 0;
    std::vector<unsigned char> bgra;
    bool empty() const { return bgra.empty(); }
};

struct Monitor {
    Rect r;
    bool primary = false;
    uint32_t id = 0;  // macOS: CGDirectDisplayID
};

struct Window {
    uint64_t id = 0;  // X11 window / CGWindowID
    int pid = 0;
    std::string title, process;
    Rect r;
    bool minimized = false;
};

struct Target {
    enum class Kind { Monitor, Window, Region };
    Kind kind = Kind::Monitor;
    Rect area;            // desktop coordinates of what is captured
    Rect monitor;         // the monitor it is on
    uint32_t display = 0;  // Monitor::id
    uint64_t window = 0;
    std::string label;    // "monitor 2", "window \"...\"", "the selected region"
};

// 48 kHz stereo 16 bit, filled by a capture callback and drained by the recorder.
struct PcmQueue {
    static constexpr int kRate = 48000, kChannels = 2;
    std::mutex mu;
    std::deque<short> samples;
    void push(const short* data, size_t count) {
        std::lock_guard<std::mutex> lk(mu);
        samples.insert(samples.end(), data, data + count);
        // Device clocks drift from ours: never let one stream fall more than a second behind.
        const size_t limit = (size_t)kRate * kChannels;
        if (samples.size() > limit) samples.erase(samples.begin(), samples.end() - limit / 3);
    }
};

struct AudioStream {
    virtual ~AudioStream() = default;
    PcmQueue queue;
};

class FrameSource {
public:
    virtual ~FrameSource() = default;
    // Takes the newest picture, if there is a new one. A still screen may deliver none.
    virtual bool poll(Image& out) = 0;
    virtual bool gone() { return false; }  // the window was closed, or the system ended the stream
};

struct SourceOptions {
    bool cursor = true;
    bool system_audio = false;
    const std::atomic<bool>* cancel = nullptr;
};

struct Source {
    std::unique_ptr<FrameSource> frames;      // null = failed, see error
    std::unique_ptr<AudioStream> system_audio;  // null = not asked for or not available (see note)
    std::string error, note;
};

class VideoWriter {
public:
    virtual ~VideoWriter() = default;
    // `path` exists already (empty). w and h are even.
    virtual bool open(const std::filesystem::path& path, int w, int h, bool audio, std::string& error) = 0;
    // Times in seconds since the start of the recording, increasing.
    virtual bool video(const std::vector<unsigned char>& bgra, double time) = 0;
    virtual bool audio(const std::vector<short>& pcm, long long first_frame) = 0;
    // `end`: how long the video is. False when the file could not be completed.
    virtual bool finalize(double end) = 0;
    virtual int frame_rate() const { return 30; }
};

// ---- implemented per system

// Permission and session checks. False with a sentence for the user in `error`.
bool available(bool recording, std::string& error);
// True where the system lets the user choose what is captured and lists no windows (Wayland).
bool uses_system_picker();
std::vector<Monitor> monitors();
bool active_window(Window& out);  // false for the desktop, or when the system does not say
std::vector<Window> windows();

bool grab_still(const Target& t, Image& out, std::string& error, const std::atomic<bool>* cancel);
Source open_source(const Target& t, const SourceOptions& o);
std::unique_ptr<VideoWriter> make_writer();

bool encode_png(const Image& img, std::vector<unsigned char>& out);
bool encode_jpeg(const Image& img, std::vector<unsigned char>& out);
// Smooth resize.
Image resize(const Image& img, int w, int h);

// Text on a picture, word boxes in picture pixels.
bool ocr(const Image& img, std::vector<tools::screen::Line>& lines, std::string& error);

std::filesystem::path user_dir(bool video);  // the user's Videos (Movies) or Pictures folder; empty if unknown
bool open_file(const std::filesystem::path& p, std::string& error);
// Puts a PNG on the clipboard without the front end's help; false where only the front end can.
bool copy_png(const std::vector<unsigned char>& png);

}  // namespace vc::capture::posix
