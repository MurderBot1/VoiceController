// System & media: volume, mute, media keys, system stats, lock
#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "input/win_hotkey.h"
#include "util.h"

using Microsoft::WRL::ComPtr;

namespace vc::tools {
namespace {

// COM objects are created per call on the calling (worker) thread.
struct CoScope {
    bool ok;
    CoScope() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~CoScope() { if (ok) CoUninitialize(); }
};

ComPtr<IAudioEndpointVolume> endpoint() {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    ComPtr<IAudioEndpointVolume> vol;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return nullptr;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev))) return nullptr;
    if (FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&vol))) return nullptr;
    return vol;
}

std::string volume_status(IAudioEndpointVolume* v) {
    float lvl = 0;
    BOOL mute = FALSE;
    v->GetMasterVolumeLevelScalar(&lvl);
    v->GetMute(&mute);
    return "Volume is " + std::to_string((int)std::lround(lvl * 100)) + "%" + (mute ? " (muted)" : "");
}

void send_key(WORD vk) {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = vk;
    in[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    in[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    in[0].ki.dwExtraInfo = in[1].ki.dwExtraInfo = win_hotkey::kReplayMarker;
    SendInput(2, in, sizeof(INPUT));
}

double cpu_percent() {
    auto ft = [](const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    FILETIME i1, k1, u1, i2, k2, u2;
    GetSystemTimes(&i1, &k1, &u1);
    Sleep(300);
    GetSystemTimes(&i2, &k2, &u2);
    double idle = (double)(ft(i2) - ft(i1)), total = (double)((ft(k2) - ft(k1)) + (ft(u2) - ft(u1)));
    return total > 0 ? 100.0 * (1.0 - idle / total) : 0.0;
}

}  // namespace

void register_system_tools(Registry& r) {
    r.add({"get_volume", "Get the current system volume and mute state.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               CoScope co;
               auto v = endpoint();
               return v ? volume_status(v.Get()) : "Error: no audio output device";
           },
           nullptr});

    r.add({"set_volume", "Set the system volume to an absolute level (0-100) or change it relatively. Use `delta` for 'a bit louder/quieter' (e.g. +10 / -10).",
           schema_object({{"level", prop_int("Absolute volume 0-100")}, {"delta", prop_int("Relative change, -100 to 100")}}), Tier::Safe,
           [](const json& a) -> std::string {
               CoScope co;
               auto v = endpoint();
               if (!v) return "Error: no audio output device";
               float cur = 0;
               v->GetMasterVolumeLevelScalar(&cur);
               double target = cur * 100.0;
               if (a.contains("level") && a["level"].is_number()) target = a["level"].get<double>();
               else if (a.contains("delta") && a["delta"].is_number()) target += a["delta"].get<double>();
               else return "Error: give either level or delta";
               target = std::clamp(target, 0.0, 100.0);
               v->SetMasterVolumeLevelScalar((float)(target / 100.0), nullptr);
               if (target > 0) v->SetMute(FALSE, nullptr);
               return volume_status(v.Get());
           },
           nullptr});

    r.add({"toggle_mute", "Mute, unmute or toggle mute of the system audio.",
           schema_object({{"action", prop_enum("mute, unmute or toggle (default toggle)", {"mute", "unmute", "toggle"})}}), Tier::Safe,
           [](const json& a) -> std::string {
               CoScope co;
               auto v = endpoint();
               if (!v) return "Error: no audio output device";
               BOOL cur = FALSE;
               v->GetMute(&cur);
               std::string act = a.value("action", "toggle");
               BOOL want = act == "mute" ? TRUE : act == "unmute" ? FALSE : !cur;
               v->SetMute(want, nullptr);
               return want ? "Muted" : "Unmuted";
           },
           nullptr});

    r.add({"media_control", "Control media playback: play/pause, next track, previous track or stop.",
           schema_object({{"action", prop_enum("Playback action", {"play_pause", "next", "previous", "stop"})}}, {"action"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string act = a.value("action", "");
               WORD vk = act == "play_pause" ? VK_MEDIA_PLAY_PAUSE : act == "next" ? VK_MEDIA_NEXT_TRACK
                       : act == "previous" ? VK_MEDIA_PREV_TRACK : act == "stop" ? VK_MEDIA_STOP : 0;
               if (!vk) return "Unknown action '" + act + "'";
               send_key(vk);
               return "Sent " + act;
           },
           nullptr});

    r.add({"get_system_stats", "Report CPU load, memory use, disk space, battery and uptime.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               char buf[512];
               MEMORYSTATUSEX ms{sizeof(ms)};
               GlobalMemoryStatusEx(&ms);
               ULARGE_INTEGER freeb, total, tf;
               GetDiskFreeSpaceExW(L"C:\\", &freeb, &total, &tf);
               SYSTEM_POWER_STATUS ps{};
               GetSystemPowerStatus(&ps);
               ULONGLONG up = GetTickCount64() / 1000;
               std::string batt = ps.BatteryFlag == 128 || ps.BatteryLifePercent == 255
                                      ? "no battery"
                                      : std::to_string((int)ps.BatteryLifePercent) + "%" + (ps.ACLineStatus == 1 ? " (charging/plugged in)" : "");
               snprintf(buf, sizeof(buf), "CPU %.0f%%, memory %.1f of %.1f GB used, C: drive %.0f GB free, battery %s, uptime %llu h %llu min",
                        cpu_percent(), (ms.ullTotalPhys - ms.ullAvailPhys) / 1073741824.0, ms.ullTotalPhys / 1073741824.0,
                        freeb.QuadPart / 1073741824.0, batt.c_str(), up / 3600, (up / 60) % 60);
               return buf;
           },
           nullptr});

    r.add({"lock_screen", "Lock the Windows session (requires the user's confirmation).", schema_object(json::object()), Tier::Confirm,
           [](const json&) -> std::string { return LockWorkStation() ? "Locked" : "Error: could not lock"; },
           [](const json&) { return std::string("Lock this PC"); }});
}

}  // namespace vc::tools
