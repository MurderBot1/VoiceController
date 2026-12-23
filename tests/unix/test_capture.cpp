// macOS/Linux screenshots, screen recording and screen reading. The encoders and OCR run everywhere; the screen itself
// is only touched on an X11 display made for tests (Xvfb, VC_CAPTURE_X11_TEST=1).
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unistd.h>

#include "posix/capture_unix.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"
#ifndef __APPLE__
#include "linux/capture_linux.h"
#endif

namespace cap = vc::capture::posix;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        std::string t = (fs::temp_directory_path() / "vc-capture-XXXXXX").string();
        if (mkdtemp(t.data())) path = t;
    }
    ~TempDir() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

std::vector<cap::Monitor> two_monitors() {
    std::vector<cap::Monitor> m = {{{1920, 0, 2560, 1440}, false, 7}, {{0, 0, 1920, 1080}, true, 3}};
    cap::sort_monitors(m);
    return m;
}

// Blocky 5x7 capitals, enough for the words the OCR test reads.
void draw_text(cap::Image& img, const std::string& text, int x, int y, int scale) {
    auto glyph = [](char c) -> const char* {
        switch (c) {
            case 'O': return ".###.#...##...##...##...##...#.###.";
            case 'P': return "####.#...##...#####.#....#....#....";
            case 'E': return "######....#....####.#....#....#####";
            case 'N': return "#...###..###..##.#.##..###..###...#";
            case 'F': return "######....#....####.#....#....#....";
            case 'I': return "#####..#....#....#....#....#..#####";
            case 'L': return "#....#....#....#....#....#....#####";
            case 'T': return "#####..#....#....#....#....#....#..";
            case 'H': return "#...##...##...#######...##...##...#";
            default: return nullptr;
        }
    };
    for (char c : text) {
        if (const char* g = glyph(c))
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col) {
                    if (g[row * 5 + col] != '#') continue;
                    for (int dy = 0; dy < scale; ++dy)
                        for (int dx = 0; dx < scale; ++dx) {
                            unsigned char* p = &img.bgra[((size_t)(y + row * scale + dy) * img.width + x + col * scale + dx) * 4];
                            p[0] = p[1] = p[2] = 0;
                        }
                }
        x += 6 * scale;
    }
}

cap::Image blank(int w, int h, unsigned char value = 255) {
    cap::Image img;
    img.width = w;
    img.height = h;
    img.bgra.assign((size_t)w * h * 4, value);
    return img;
}

}  // namespace

TEST(capture_monitors_are_named_left_to_right) {
    const auto m = two_monitors();
    CHECK(m[0].id == 3 && m[1].id == 7);
    CHECK(cap::pick_monitor(m, "", 1) == 1);
    CHECK(cap::pick_monitor(m, "1", 1) == 0);
    CHECK(cap::pick_monitor(m, "2", 0) == 1);
    CHECK(cap::pick_monitor(m, "left", 1) == 0);
    CHECK(cap::pick_monitor(m, "right", 0) == 1);
    CHECK(cap::pick_monitor(m, "primary", 1) == 0);
    CHECK(cap::pick_monitor(m, "other", 0) == 1);
    CHECK(cap::pick_monitor(m, "middle", 0) == -1);
    CHECK(cap::pick_monitor(m, "3", 0) == -1);
    CHECK(cap::pick_monitor(m, "0", 0) == -1);
}

TEST(capture_region_stays_on_one_monitor) {
    cap::Target t;
    std::string error;
    CHECK(cap::region_target(two_monitors(), {1800, 10, 500, 100}, t, error));
    CHECK(t.display == 7 && t.area.x == 1920 && t.area.w == 380 && t.area.h == 100);
    CHECK(!cap::region_target(two_monitors(), {-500, -500, 100, 100}, t, error) && !error.empty());
    CHECK(!cap::region_target(two_monitors(), {10, 10, 4, 4}, t, error));
}

TEST(capture_files_never_replace_one_another) {
    TempDir d;
    const auto a = cap::reserve_file(d.path / "new", "Screenshot x", "png");
    const auto b = cap::reserve_file(d.path / "new", "Screenshot x", "png");
    CHECK(a.filename() == "Screenshot x.png");
    CHECK(b.filename() == "Screenshot x (2).png");
    cap::set_output_dirs_for_tests(d.path / "new", d.path / "new");
    CHECK(cap::last_capture("recording").empty());
    CHECK(!cap::last_capture("screenshot").empty());
    cap::set_output_dirs_for_tests({}, {});
}

TEST(capture_resize_averages) {
    cap::Image img = blank(4, 2, 0);
    for (int x = 2; x < 4; ++x)
        for (int y = 0; y < 2; ++y) img.bgra[(size_t)(y * 4 + x) * 4] = 200;
    const auto half = cap::resize(img, 2, 1);
    CHECK(half.width == 2 && half.bgra[0] == 0 && half.bgra[4] == 200);
    const auto one = cap::resize(img, 1, 1);
    CHECK(one.bgra[0] == 100);
    const auto big = cap::resize(img, 8, 4);
    CHECK(big.width == 8 && big.bgra[0] == 0 && big.bgra[7 * 4] == 200);
}

TEST(capture_tools_match_windows) {
    vc::tools::Registry r;
    vc::tools::register_capture_tools(r);
    vc::tools::register_screen_tools(r);
    using vc::tools::Tier;
    const std::pair<const char*, Tier> expected[] = {
        {"screenshot", Tier::Moderate},        {"screen_record", Tier::Moderate}, {"stop_recording", Tier::Safe},
        {"open_last_capture", Tier::Moderate}, {"read_screen", Tier::Moderate},   {"look_at_screen", Tier::Moderate}};
    for (auto& [name, tier] : expected) {
        const auto* t = r.find(name);
        CHECK(t && t->tier == tier);
    }
    CHECK(r.find("read_screen")->private_result && r.find("look_at_screen")->private_result);
    CHECK(r.find("screen_record")->parameters["properties"].contains("duration_seconds"));
    CHECK(r.find("screen_record")->parameters["properties"].contains("microphone"));
    CHECK(r.find("stop_recording")->run(vc::tools::json::object()) == "Error: There is no recording to stop.");
}

TEST(capture_png_and_jpeg) {
    const cap::Image img = blank(64, 32, 128);
    std::vector<unsigned char> png, jpeg;
    CHECK(cap::encode_png(img, png) && png.size() > 24 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
    CHECK(png[19] == 64 && png[23] == 32);  // width and height in the header
    CHECK(cap::encode_jpeg(img, jpeg) && jpeg.size() > 2 && jpeg[0] == 0xFF && jpeg[1] == 0xD8);
}

TEST(capture_writes_an_mp4_with_sound) {
    TempDir d;
    const fs::path file = cap::reserve_file(d.path, "Recording test", "mp4");
    auto writer = cap::make_writer();
    std::string error;
    const int w = 322, h = 242;  // even, not a multiple of 16
    const bool opened = writer->open(file, w, h, true, error);
    CHECK(opened);
    if (!opened) {
        std::printf("  %s\n", error.c_str());
        return;
    }
    long long frames = 0;
    for (int i = 0; i < 30; ++i) {
        const cap::Image img = blank(w, h, (unsigned char)(i * 8));
        CHECK(writer->video(img.bgra, i / 30.0));
        std::vector<short> pcm(1600 * 2);
        for (size_t s = 0; s < pcm.size(); ++s) pcm[s] = (short)((s / 100 % 2) ? 3000 : -3000);
        CHECK(writer->audio(pcm, frames));
        frames += 1600;
    }
    CHECK(writer->finalize(1.0));
    writer.reset();
    const std::string data = slurp(file);
    CHECK(data.size() > 1000);
    CHECK(data.find("ftyp") != std::string::npos);
    CHECK(data.find("moov") != std::string::npos);
    CHECK(data.find("avc1") != std::string::npos);
    CHECK(data.find("mp4a") != std::string::npos);
    if (const char* keep = std::getenv("VC_CAPTURE_KEEP_MP4")) fs::copy_file(file, keep, fs::copy_options::overwrite_existing);
}

TEST(capture_ocr_reads_text) {
    cap::Image img = blank(420, 120);
    draw_text(img, "OPEN FILE", 30, 40, 5);
    std::vector<vc::tools::screen::Line> lines;
    std::string error;
    CHECK(cap::ocr(img, lines, error));
    std::string all;
    for (const auto& line : lines)
        for (const auto& word : line) {
            all += word.text + " ";
            CHECK(word.x >= 0 && word.y >= 20 && word.x + word.w <= 420 && word.y + word.h <= 100);
        }
    std::printf("  read: %s%s\n", all.c_str(), error.c_str());
    CHECK(all.find("OPEN") != std::string::npos || all.find("FILE") != std::string::npos);
}

#ifndef __APPLE__
TEST(capture_user_dirs) {
    const std::string config = "# comment\nXDG_PICTURES_DIR=\"$HOME/Bilder\"\nXDG_VIDEOS_DIR=\"/data/clips/\"\n"
                               "XDG_MUSIC_DIR=\"$HOME/\"\n";
    CHECK(cap::parse_user_dir(config, "XDG_PICTURES_DIR", "/home/a") == "/home/a/Bilder");
    CHECK(cap::parse_user_dir(config, "XDG_VIDEOS_DIR", "/home/a") == "/data/clips");
    CHECK(cap::parse_user_dir(config, "XDG_MUSIC_DIR", "/home/a").empty());
    CHECK(cap::parse_user_dir(config, "XDG_DESKTOP_DIR", "/home/a").empty());
}

// The whole path on a real X server: only on the empty one the test run makes (xvfb-run).
TEST(capture_x11_screenshot_and_recording) {
    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const char* ci = std::getenv("CI");
    const char* asked = std::getenv("VC_CAPTURE_X11_TEST");
    if (!display || !*display || (wayland && *wayland) || (!ci && !asked)) {
        std::printf("  skipped (no test X server)\n");
        return;
    }
    TempDir d;
    cap::set_output_dirs_for_tests(d.path, d.path);
    auto host = vc::tools::capture::unix_host();
    const auto shot = host.screenshot({{"target", "monitor"}}, nullptr);
    CHECK(shot.ok);
    std::printf("  %s\n", shot.message.c_str());
    CHECK(!cap::last_capture("screenshot").empty());

    const auto started = host.record({{"target", "monitor"}, {"system_audio", false}}, nullptr);
    CHECK(started.ok);
    std::printf("  %s\n", started.message.c_str());
    if (started.ok) {
        CHECK(host.recording());
        CHECK(!host.record({}, nullptr).ok);
        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
        const auto stopped = host.stop(started.id);
        CHECK(stopped.ok);
        std::printf("  %s\n", stopped.message.c_str());
        CHECK(!host.recording());
        const auto file = cap::last_capture("recording");
        CHECK(!file.empty() && slurp(file).find("moov") != std::string::npos);
    }
    cap::set_output_dirs_for_tests({}, {});
}
#endif
