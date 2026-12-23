#pragma once
// The device and system tools of the macOS/Linux app (volume, media, brightness, radios, audio outputs, per-app
// volume, dark mode, power, lock). Names, schemas, tiers and results follow the Windows tools (tools/system.cpp,
// tools/device_tools.cpp). The tool logic is here; the OS calls come in through SystemBackend (src/linux/system_linux.cpp,
// src/mac/system_mac.mm), so tests can use a fake one that changes nothing.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "posix/tools_unix_common.h"
#include "tools/registry.h"

namespace vc::tools::uniximpl {

struct Screen {
    bool builtin = false;
    int percent = 0;
    std::function<bool(int percent)> set;
};

struct Radio {
    std::string kind;  // "wifi" or "bluetooth"
    bool on = false;
};

struct AudioOutput {
    std::string id, name;
    bool is_default = false;
};

struct AppStream {
    std::string app, id;
    int percent = 0;
    bool muted = false;
};

// Every `std::string` returning call that changes something returns "" on success, else a message starting "Error:".
// A member left empty means this OS cannot do it: the matching tool is then not registered.
struct SystemBackend {
    std::function<std::vector<Screen>()> screens;

    std::function<std::string(std::vector<Radio>&)> radios;
    std::function<std::string(const std::string& kind, bool on)> set_radio;

    std::function<std::string(std::vector<AudioOutput>&)> outputs;
    std::function<std::string(const std::string& id)> set_output;

    std::function<std::string(VolumeState&)> volume;
    std::function<std::string(int percent)> set_volume;
    std::function<std::string(bool mute)> set_mute;

    std::function<std::string(std::vector<AppStream>&)> app_streams;
    std::function<std::string(const AppStream&, int percent, int mute)> set_app_stream;  // -1 = leave alone

    std::function<std::string(const std::string& action)> media;  // returns the whole result
    std::function<std::string()> lock;

    std::function<std::string(bool& dark)> dark;
    std::function<std::string(bool dark)> set_dark;

    std::function<std::string(const std::string& action)> power_check;  // can this be done at all?
    std::function<std::string(const std::string& action)> power;        // sleep, hibernate, shutdown, restart, now
    int power_delay_ms = 15000;                                        // shutdown/restart: time to say "cancel"

    std::string machine = "PC";  // in descriptions and confirmation prompts
};

void register_system_tools(Registry& r, SystemBackend backend);
SystemBackend native_system_backend();  // per OS

// One pending action that runs after a delay unless cancelled. Quitting the app drops it.
void schedule_action(int delay_ms, std::function<void()> fn);
bool cancel_action();  // false when nothing was pending

// DDC/CI (external monitor brightness, VCP code 0x10) message bytes, as written to I2C address 0x37.
std::vector<uint8_t> ddc_get_brightness_request();
std::vector<uint8_t> ddc_set_brightness_request(int value);
bool ddc_parse_brightness_reply(const uint8_t* data, size_t n, int& current, int& maximum);

// ---- processes (posix/process_tools_unix.cpp) ------------------------------------------------------------------
bool is_critical_unix_process(const std::string& name);
void register_unix_process_tools(Registry& r);

}  // namespace vc::tools::uniximpl
