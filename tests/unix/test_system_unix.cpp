// System, process and timer tools on macOS/Linux. The device tools run against a fake backend; the only real process
// ended is a child these tests start themselves.
#ifndef _WIN32

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

#include "posix/system_tools.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/timers.h"
#include "util.h"

using namespace vc;
using namespace vc::tools;
using namespace vc::tools::uniximpl;

namespace {

struct Fake {
    VolumeState volume{40, true, true};
    std::vector<AudioOutput> outputs{{"a", "Built-in Speakers", true}, {"b", "USB Headset", false}};
    std::vector<AppStream> apps{{"spotify", "1", 50, false}, {"firefox", "2", 100, false}};
    int bright = 40;
    bool dark = false;
    std::atomic<int> powered{0};
};

SystemBackend backend(const std::shared_ptr<Fake>& f) {
    SystemBackend b;
    b.screens = [f] {
        Screen s;
        s.builtin = true;
        s.percent = f->bright;
        s.set = [f](int p) { f->bright = p; return true; };
        return std::vector<Screen>{s};
    };
    b.radios = [](std::vector<Radio>& out) { out = {{"wifi", true}}; return std::string(); };
    b.set_radio = [](const std::string&, bool) { return std::string(); };
    b.outputs = [f](std::vector<AudioOutput>& out) { out = f->outputs; return std::string(); };
    b.set_output = [f](const std::string& id) {
        for (auto& o : f->outputs) o.is_default = o.id == id;
        return std::string();
    };
    b.volume = [f](VolumeState& st) { st = f->volume; return std::string(); };
    b.set_volume = [f](int p) { f->volume.percent = p; return std::string(); };
    b.set_mute = [f](bool m) { f->volume.muted = m; return std::string(); };
    b.app_streams = [f](std::vector<AppStream>& out) { out = f->apps; return std::string(); };
    b.set_app_stream = [](const AppStream&, int, int) { return std::string(); };
    b.media = [](const std::string& a) { return "Sent " + a; };
    b.lock = [] { return std::string(); };
    b.dark = [f](bool& d) { d = f->dark; return std::string(); };
    b.set_dark = [f](bool d) { f->dark = d; return std::string(); };
    b.power_check = [](const std::string& a) {
        return a == "hibernate" ? std::string("Error: cannot hibernate") : std::string();
    };
    b.power = [f](const std::string&) { ++f->powered; return std::string(); };
    b.power_delay_ms = 100;
    return b;
}

std::string call(const Registry& r, const char* name, const json& args = json::object()) {
    const Tool* t = r.find(name);
    return t ? t->run(args) : "missing tool";
}
bool contains(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

}  // namespace

TEST(system_tools_volume_and_brightness) {
    auto f = std::make_shared<Fake>();
    Registry r;
    register_system_tools(r, backend(f));
    CHECK(call(r, "get_volume") == "Volume is 40% (muted)");
    CHECK(call(r, "set_volume", {{"delta", 70}}) == "Volume is 100%");
    CHECK(!f->volume.muted);
    CHECK(contains(call(r, "set_volume"), "level or delta"));
    CHECK(call(r, "toggle_mute") == "Muted");
    CHECK(call(r, "get_brightness") == "Built-in screen brightness 40%.");
    CHECK(call(r, "set_brightness", {{"delta", -100}}) == "Built-in screen brightness 0%.");
    CHECK(contains(call(r, "set_brightness"), "level or delta"));
    CHECK(contains(call(r, "media_control", {{"action", "rewind"}}), "Unknown action"));
    CHECK(call(r, "lock_screen") == "Locked");
}

TEST(system_tools_outputs_apps_radios_dark) {
    auto f = std::make_shared<Fake>();
    Registry r;
    register_system_tools(r, backend(f));
    CHECK(contains(call(r, "list_audio_outputs"), "Built-in Speakers  (current)"));
    CHECK(call(r, "set_audio_output", {{"name", "headset"}}) == "Audio output is now USB Headset");
    CHECK(contains(call(r, "set_audio_output", {{"name", "projector"}}), "no output device matches"));
    CHECK(contains(call(r, "set_audio_output", {{"name", "s"}}), "be more specific"));
    CHECK(call(r, "set_app_volume", {{"app", "Spotify.exe"}, {"delta", -20}, {"mute", "mute"}}) == "spotify: 30% (muted)\n");
    CHECK(contains(call(r, "set_app_volume", {{"app", "vlc"}, {"level", 10}}), "not playing audio"));
    CHECK(contains(call(r, "set_app_volume", {{"app", "spotify"}}), "level, delta or mute"));
    CHECK(call(r, "get_radios") == "Wi-Fi is on.");
    CHECK(call(r, "set_radio", {{"radio", "wifi"}, {"on", false}}) == "Wi-Fi is off.");
    CHECK(contains(call(r, "set_radio", {{"radio", "lte"}, {"on", true}}), "give radio and on"));
    CHECK(call(r, "dark_mode", {{"action", "toggle"}}) == "Dark mode is on");
    CHECK(call(r, "dark_mode", {{"action", "status"}}) == "Dark mode is on");
}

TEST(system_tools_tiers_and_missing_features) {
    auto f = std::make_shared<Fake>();
    Registry r;
    register_system_tools(r, backend(f));
    for (const char* n : {"set_radio", "power_action", "lock_screen"}) CHECK(r.find(n) && r.find(n)->tier == Tier::Confirm);
    CHECK(r.find("set_audio_output")->tier == Tier::Moderate);
    for (const char* n : {"get_volume", "set_volume", "set_brightness", "set_app_volume", "dark_mode"})
        CHECK(r.find(n) && r.find(n)->tier == Tier::Safe);
    CHECK(r.find("power_action")->auto_approve({{"action", "cancel"}}));
    CHECK(!r.find("power_action")->auto_approve({{"action", "shutdown"}}));
    CHECK(r.find("set_radio")->auto_approve({{"radio", "wifi"}, {"on", true}}));
    CHECK(!r.find("set_radio")->auto_approve({{"radio", "wifi"}, {"on", false}}));

    SystemBackend without = backend(f);
    without.app_streams = nullptr;
    Registry r2;
    register_system_tools(r2, without);
    CHECK(!r2.find("list_app_volumes") && !r2.find("set_app_volume"));
}

TEST(system_tools_power_waits_and_can_be_cancelled) {
    auto f = std::make_shared<Fake>();
    Registry r;
    SystemBackend b = backend(f);
    b.power_delay_ms = 2000;
    register_system_tools(r, b);
    CHECK(contains(call(r, "power_action", {{"action", "hibernate"}}), "cannot hibernate"));
    CHECK(contains(call(r, "power_action", {{"action", "shutdown"}}), "Shutting down in 2 seconds"));
    CHECK(f->powered == 0);
    CHECK(call(r, "power_action", {{"action", "cancel"}}) == "Cancelled the shutdown");
    CHECK(contains(call(r, "power_action", {{"action", "cancel"}}), "no shutdown is pending"));
    std::this_thread::sleep_for(std::chrono::milliseconds(2300));
    CHECK(f->powered == 0);

    Registry quick;
    register_system_tools(quick, backend(f));
    call(quick, "power_action", {{"action", "restart"}});
    for (int i = 0; i < 300 && f->powered == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(f->powered == 1);
}

TEST(system_ddc_messages) {
    CHECK(ddc_get_brightness_request() == (std::vector<uint8_t>{0x51, 0x82, 0x01, 0x10, 0xAC}));
    const auto set = ddc_set_brightness_request(50);
    CHECK(set.size() == 7 && set[4] == 0 && set[5] == 50);
    uint8_t reply[11] = {0x6E, 0x88, 0x02, 0x00, 0x10, 0x00, 0x00, 100, 0x00, 40, 0};
    reply[10] = 0x50;
    for (int i = 0; i < 10; ++i) reply[10] ^= reply[i];
    int cur = 0, max = 0;
    CHECK(ddc_parse_brightness_reply(reply, sizeof(reply), cur, max));
    CHECK(cur == 40 && max == 100);
    reply[10] ^= 1;
    CHECK(!ddc_parse_brightness_reply(reply, sizeof(reply), cur, max));
    CHECK(!ddc_parse_brightness_reply(reply, 4, cur, max));
}

TEST(system_processes) {
    CHECK(is_critical_unix_process("systemd"));
    CHECK(is_critical_unix_process("WindowServer"));
    CHECK(!is_critical_unix_process("firefox"));
    Registry r;
    register_unix_process_tools(r);
    CHECK(r.find("list_processes")->tier == Tier::Safe);
    CHECK(r.find("end_process")->tier == Tier::Confirm);
    CHECK(contains(call(r, "list_processes", {{"count", 3}}), "Top processes by memory:"));
    CHECK(contains(call(r, "list_processes", {{"sort_by", "cpu"}}), "% CPU"));
    for (const json& bad : {json{{"pid", 0}}, json{{"pid", -1}}, json{{"pid", "12"}}, json::object()})
        CHECK(contains(call(r, "end_process", bad), "Error"));
    CHECK(contains(call(r, "end_process", {{"pid", 1}}), "Error"));
    CHECK(contains(call(r, "end_process", {{"pid", static_cast<int>(getpid())}}), "VoiceController itself"));

    const pid_t child = fork();
    if (child == 0) {
        execl("/bin/sleep", "sleep", "30", static_cast<char*>(nullptr));
        _exit(127);
    }
    CHECK(child > 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(contains(r.find("end_process")->describe({{"pid", static_cast<int>(child)}}), "Force-end 1"));
    CHECK(contains(call(r, "end_process", {{"pid", static_cast<int>(child)}}), "Ended 1 of 1"));
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

TEST(system_tools_in_the_app_registry) {
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / ("vc_system_timers_" + std::to_string(getpid()) + ".json");
    timers::set_storage_path_for_tests(file);
    Registry r;
    register_builtin_tools(r);  // registering touches nothing on the machine
    for (const char* n : {"set_timer", "list_timers", "cancel_timer", "snooze_timer", "list_processes", "end_process",
                          "get_volume", "set_volume", "toggle_mute", "media_control", "lock_screen", "get_system_stats",
                          "get_brightness", "set_brightness"})
        CHECK(r.find(n) != nullptr);
    CHECK(contains(call(r, "set_timer", {{"minutes", 5}, {"message", "tea"}}), "tea"));
    CHECK(contains(call(r, "list_timers"), "tea"));
    CHECK(contains(call(r, "cancel_timer", {{"id", 1}}), "Cancelled"));
    CHECK(contains(call(r, "get_system_stats"), "uptime"));
    std::error_code ec;
    fs::remove(file, ec);
    timers::set_storage_path_for_tests(fs::temp_directory_path() / "vc_system_timers_unused.json");
}

#endif  // !_WIN32
