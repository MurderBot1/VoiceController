// Devices and Windows settings: brightness, Wi-Fi/Bluetooth, audio output, per-app volume, dark mode, power.
#include <windows.h>
#include <audiopolicy.h>
#include <highlevelmonitorconfigurationapi.h>
#include <mmdeviceapi.h>
#include <physicalmonitorenumerationapi.h>
#include <powrprof.h>
#include <wbemidl.h>
#include <wrl/client.h>
// Must follow mmdeviceapi.h.
#include <functiondiscoverykeys_devpkey.h>

#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <cmath>
#include <thread>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "util.h"

#pragma comment(lib, "dxva2.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "runtimeobject.lib")

using Microsoft::WRL::ComPtr;

namespace vc::tools {
namespace {

struct Com {
    bool ok;
    Com() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~Com() { if (ok) CoUninitialize(); }
};

// ---- brightness -----------------------------------------------------------------------------------------------

// A BSTR or VARIANT that frees itself.
struct Bstr {
    BSTR s;
    explicit Bstr(const wchar_t* t) : s(SysAllocString(t)) {}
    ~Bstr() { SysFreeString(s); }
    operator BSTR() const { return s; }
};
struct Variant {
    VARIANT v;
    Variant() { VariantInit(&v); }
    ~Variant() { VariantClear(&v); }
};

struct Monitor {
    PHYSICAL_MONITOR pm;
    DWORD min = 0, cur = 0, max = 0;
};

// External monitors that answer DDC/CI. Call destroy() on the result.
std::vector<Monitor> ddc_monitors() {
    std::vector<Monitor> out;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR h, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* v = reinterpret_cast<std::vector<Monitor>*>(lp);
            DWORD n = 0;
            if (!GetNumberOfPhysicalMonitorsFromHMONITOR(h, &n) || !n) return TRUE;
            std::vector<PHYSICAL_MONITOR> pm(n);
            if (!GetPhysicalMonitorsFromHMONITOR(h, n, pm.data())) return TRUE;
            for (auto& m : pm) {
                Monitor x{m};
                if (GetMonitorBrightness(m.hPhysicalMonitor, &x.min, &x.cur, &x.max) && x.max > x.min) v->push_back(x);
                else DestroyPhysicalMonitor(m.hPhysicalMonitor);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

void destroy(std::vector<Monitor>& v) {
    for (auto& m : v) DestroyPhysicalMonitor(m.pm.hPhysicalMonitor);
}

// Built-in laptop panels are driven through WMI (root\wmi). Reads the panel's brightness into `value`, or with
// want >= 0 sets it.
bool wmi_brightness(int want, int& value) {
    bool ok = false;
    std::thread([&] {  // own apartment: the caller's thread may be in either kind
        Com com;
        if (!com.ok) return;
        ComPtr<IWbemLocator> locator;
        ComPtr<IWbemServices> services;
        if (FAILED(CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator))) ||
            FAILED(locator->ConnectServer(Bstr(L"ROOT\\WMI"), nullptr, nullptr, nullptr, WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr,
                                          nullptr, &services)) ||
            FAILED(CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                     RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)))
            return;
        const wchar_t* cls = want < 0 ? L"WmiMonitorBrightness" : L"WmiMonitorBrightnessMethods";
        ComPtr<IEnumWbemClassObject> instances;
        ComPtr<IWbemClassObject> first;
        ULONG got = 0;
        if (FAILED(services->CreateInstanceEnum(Bstr(cls), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &instances)) ||
            FAILED(instances->Next(10000, 1, &first, &got)) || !got)
            return;  // a desktop PC has no instance
        Variant v;
        if (want < 0) {
            if (SUCCEEDED(first->Get(L"CurrentBrightness", 0, &v.v, nullptr, nullptr)) && SUCCEEDED(VariantChangeType(&v.v, &v.v, 0, VT_I4))) {
                value = v.v.lVal;
                ok = true;
            }
            return;
        }
        Variant path, timeout, level;
        ComPtr<IWbemClassObject> methods, signature, in;
        if (FAILED(first->Get(L"__PATH", 0, &path.v, nullptr, nullptr)) || path.v.vt != VT_BSTR ||
            FAILED(services->GetObject(Bstr(cls), 0, nullptr, &methods, nullptr)) ||
            FAILED(methods->GetMethod(L"WmiSetBrightness", 0, &signature, nullptr)) || FAILED(signature->SpawnInstance(0, &in)))
            return;
        timeout.v.vt = VT_I4;  // uint32 travels as VT_I4
        timeout.v.lVal = 0;
        level.v.vt = VT_UI1;
        level.v.bVal = static_cast<BYTE>(want);
        if (FAILED(in->Put(L"Timeout", 0, &timeout.v, 0)) || FAILED(in->Put(L"Brightness", 0, &level.v, 0)) ||
            FAILED(services->ExecMethod(path.v.bstrVal, Bstr(L"WmiSetBrightness"), 0, nullptr, in.Get(), nullptr, nullptr)))
            return;
        value = want;
        ok = true;
    }).join();
    return ok;
}

const char* kNoBrightness = "Error: no display here allows brightness control (on a desktop monitor, enable DDC/CI in its on-screen menu)";

int percent_of(const Monitor& m) { return (int)std::lround(100.0 * (m.cur - m.min) / (m.max - m.min)); }

std::string brightness(const json& a) {
    const bool has_level = a.contains("level") && a["level"].is_number(), has_delta = a.contains("delta") && a["delta"].is_number();
    auto target = [&](int cur) {
        double t = has_level ? a["level"].get<double>() : cur + a["delta"].get<double>();
        return (int)std::lround(std::clamp(t, 0.0, 100.0));
    };
    auto monitors = ddc_monitors();
    int panel = 0;
    const bool has_panel = wmi_brightness(-1, panel);
    if (monitors.empty() && !has_panel) return kNoBrightness;
    std::string out;
    for (size_t i = 0; i < monitors.size(); ++i) {
        Monitor& m = monitors[i];
        int pct = percent_of(m);
        if (has_level || has_delta) {
            const int want = target(pct);
            if (SetMonitorBrightness(m.pm.hPhysicalMonitor, m.min + (DWORD)std::lround(want / 100.0 * (m.max - m.min)))) pct = want;
            else out += "(monitor " + std::to_string(i + 1) + " rejected the change) ";
        }
        out += "Monitor " + std::to_string(i + 1) + " brightness " + std::to_string(pct) + "%. ";
    }
    destroy(monitors);
    if (has_panel) {
        if (has_level || has_delta) {
            const int want = target(panel);
            int set = 0;
            if (wmi_brightness(want, set)) panel = want;
            else out += "(the built-in screen rejected the change) ";
        }
        out += "Built-in screen brightness " + std::to_string(panel) + "%.";
    }
    return trim(out);
}

// ---- Wi-Fi / Bluetooth ----------------------------------------------------------------------------------------

// kind: "wifi" or "bluetooth"; set < 0 only reads.
std::string radios(const std::string& kind, int set) {
    std::string out;
    std::thread([&] {  // own multithreaded apartment, so blocking on the async calls is allowed
        try {
            namespace wr = winrt::Windows::Devices::Radios;
            winrt::init_apartment();
            {
                if (set >= 0 && wr::Radio::RequestAccessAsync().get() != wr::RadioAccessStatus::Allowed)
                    out = "Error: Windows denied access to the radios";
                else {
                    for (const auto& radio : wr::Radio::GetRadiosAsync().get()) {
                        const auto k = radio.Kind();
                        const std::string name = k == wr::RadioKind::WiFi ? "wifi" : k == wr::RadioKind::Bluetooth ? "bluetooth" : "";
                        if (name.empty() || (!kind.empty() && name != kind)) continue;
                        bool on = radio.State() == wr::RadioState::On;
                        if (set >= 0) {
                            if (radio.SetStateAsync(set ? wr::RadioState::On : wr::RadioState::Off).get() != wr::RadioAccessStatus::Allowed) {
                                out = "Error: Windows did not allow changing " + name;
                                break;
                            }
                            on = set != 0;
                        }
                        out += std::string(name == "wifi" ? "Wi-Fi" : "Bluetooth") + " is " + (on ? "on" : "off") + ". ";
                    }
                    if (out.empty()) out = "Error: this PC has no " + (kind.empty() ? "Wi-Fi or Bluetooth" : kind) + " radio";
                }
            }
            winrt::uninit_apartment();
        } catch (const winrt::hresult_error& e) {
            out = "Error: " + narrow(std::wstring(e.message()));
        }
    }).join();
    return trim(out);
}

// ---- audio ----------------------------------------------------------------------------------------------------

struct Device {
    std::wstring id;
    std::string name;
    bool is_default = false;
    ComPtr<IMMDevice> dev;
};

std::vector<Device> output_devices() {
    std::vector<Device> out;
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDeviceCollection> col;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)))
        return out;
    std::wstring def;
    ComPtr<IMMDevice> d;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &d))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id))) { def = id; CoTaskMemFree(id); }
    }
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        Device x;
        LPWSTR id = nullptr;
        ComPtr<IPropertyStore> props;
        if (FAILED(col->Item(i, &x.dev)) || FAILED(x.dev->GetId(&id))) continue;
        x.id = id;
        CoTaskMemFree(id);
        x.is_default = x.id == def;
        if (SUCCEEDED(x.dev->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) x.name = narrow(v.pwszVal);
            PropVariantClear(&v);
        }
        out.push_back(std::move(x));
    }
    return out;
}

std::string list_outputs() {
    Com com;
    std::string out;
    for (const auto& d : output_devices()) out += d.name + (d.is_default ? "  (current)" : "") + "\n";
    return out.empty() ? "Error: no audio output device" : out;
}

// Windows has no documented API for choosing the default device. IPolicyConfig is the interface the Sound control panel
// itself uses; it has been stable since Windows 7. The result is read back, so a future change shows up as an error.
struct IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
const CLSID kPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
const IID kIPolicyConfig = {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};

std::string set_output(const json& a) {
    Com com;
    const std::string q = to_lower(trim(a.value("name", "")));
    if (q.empty()) return "Error: which device? Use list_audio_outputs";
    std::vector<Device> hits;
    for (auto& d : output_devices())
        if (to_lower(d.name).find(q) != std::string::npos) hits.push_back(d);
    if (hits.empty()) return "Error: no output device matches '" + q + "'. Available:\n" + list_outputs();
    if (hits.size() > 1) {
        std::string names;
        for (const auto& d : hits) names += "\n" + d.name;
        return "Error: several devices match, be more specific:" + names;
    }
    ComPtr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, kIPolicyConfig, reinterpret_cast<void**>(policy.GetAddressOf()))))
        return "Error: this version of Windows does not allow switching the device from an app";
    HRESULT hr = S_OK;
    for (ERole role : {eConsole, eMultimedia, eCommunications})
        if (HRESULT h = policy->SetDefaultEndpoint(hits[0].id.c_str(), role); FAILED(h)) hr = h;
    for (const auto& d : output_devices())
        if (d.id == hits[0].id && d.is_default && SUCCEEDED(hr)) return "Audio output is now " + d.name;
    return "Error: Windows did not switch the audio output";
}

struct Session {
    std::string app;  // process name without .exe, or "system sounds"
    ComPtr<ISimpleAudioVolume> volume;
};

std::vector<Session> app_sessions() {
    std::vector<Session> out;
    for (auto& d : output_devices()) {
        ComPtr<IAudioSessionManager2> mgr;
        ComPtr<IAudioSessionEnumerator> en;
        if (FAILED(d.dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf()))) ||
            FAILED(mgr->GetSessionEnumerator(&en)))
            continue;
        int n = 0;
        en->GetCount(&n);
        for (int i = 0; i < n; ++i) {
            ComPtr<IAudioSessionControl> ctl;
            ComPtr<IAudioSessionControl2> ctl2;
            Session s;
            AudioSessionState state;
            if (FAILED(en->GetSession(i, &ctl)) || FAILED(ctl.As(&ctl2)) || FAILED(ctl.As(&s.volume))) continue;
            if (FAILED(ctl->GetState(&state)) || state == AudioSessionStateExpired) continue;
            if (ctl2->IsSystemSoundsSession() == S_OK) s.app = "system sounds";
            else {
                DWORD pid = 0;
                ctl2->GetProcessId(&pid);
                if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                    wchar_t path[MAX_PATH];
                    DWORD len = MAX_PATH;
                    if (QueryFullProcessImageNameW(p, 0, path, &len)) s.app = narrow(std::filesystem::path(path).stem().wstring());
                    CloseHandle(p);
                }
            }
            if (!s.app.empty()) out.push_back(std::move(s));
        }
    }
    return out;
}

std::string session_status(const Session& s) {
    float v = 0;
    BOOL mute = FALSE;
    s.volume->GetMasterVolume(&v);
    s.volume->GetMute(&mute);
    return s.app + ": " + std::to_string((int)std::lround(v * 100)) + "%" + (mute ? " (muted)" : "");
}

// One line per distinct app state (an app often holds several sessions across devices).
void add_line(std::string& out, const std::string& line) {
    if (("\n" + out).find("\n" + line + "\n") == std::string::npos) out += line + "\n";
}

std::string set_app_volume(const json& a) {
    Com com;
    std::string q = to_lower(trim(a.value("app", "")));
    if (q.size() > 4 && q.substr(q.size() - 4) == ".exe") q.resize(q.size() - 4);
    if (q.empty()) return "Error: which app?";
    const bool has_level = a.contains("level") && a["level"].is_number(), has_delta = a.contains("delta") && a["delta"].is_number();
    const std::string mute = a.value("mute", "");
    if (!has_level && !has_delta && mute.empty()) return "Error: give level, delta or mute";
    std::string out;
    for (auto& s : app_sessions()) {
        if (to_lower(s.app).find(q) == std::string::npos) continue;
        float cur = 0;
        s.volume->GetMasterVolume(&cur);
        if (has_level || has_delta) {
            double t = has_level ? a["level"].get<double>() : cur * 100.0 + a["delta"].get<double>();
            s.volume->SetMasterVolume((float)(std::clamp(t, 0.0, 100.0) / 100.0), nullptr);
        }
        if (mute == "mute") s.volume->SetMute(TRUE, nullptr);
        else if (mute == "unmute") s.volume->SetMute(FALSE, nullptr);
        add_line(out, session_status(s));
    }
    return out.empty() ? "Error: '" + q + "' is not playing audio right now (see list_app_volumes)" : out;
}

// ---- dark mode ------------------------------------------------------------------------------------------------

const wchar_t* kPersonalize = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

std::string dark_mode(const json& a) {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    const std::string act = a.value("action", "status");
    if (act == "status") return std::string("Dark mode is ") + (light ? "off" : "on");
    if (act != "on" && act != "off" && act != "toggle") return "Error: unknown action";
    const DWORD want = act == "on" ? 0 : act == "off" ? 1 : !light;
    for (const wchar_t* name : {L"AppsUseLightTheme", L"SystemUsesLightTheme"})
        if (RegSetKeyValueW(HKEY_CURRENT_USER, kPersonalize, name, REG_DWORD, &want, sizeof(want)) != ERROR_SUCCESS)
            return "Error: could not change the theme";
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 200, nullptr);
    return std::string("Dark mode is ") + (want ? "off" : "on");
}

// ---- power ----------------------------------------------------------------------------------------------------

bool enable_shutdown_privilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid) &&
              AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

std::string power_action(const json& a) {
    const std::string act = a.value("action", "");
    if (act != "sleep" && act != "hibernate" && act != "shutdown" && act != "restart" && act != "cancel")
        return "Error: unknown power action";
    if (!enable_shutdown_privilege()) return "Error: this account may not control power";
    if (act == "cancel")
        return AbortSystemShutdownW(nullptr) ? "Cancelled the shutdown" : "Error: no shutdown is pending";
    if (act == "sleep" || act == "hibernate")
        return SetSuspendState(act == "hibernate", FALSE, FALSE) ? "Going to " + act : "Error: Windows could not " + act;
    // Apps are not force-closed, so unsaved work can still block the shutdown; 15 s to say "cancel".
    wchar_t message[] = L"VoiceController: say 'cancel the shutdown' to stop.";
    if (!InitiateSystemShutdownExW(nullptr, message, 15, FALSE, act == "restart", SHTDN_REASON_FLAG_PLANNED))
        return "Error: could not " + act + " (Windows error " + std::to_string(GetLastError()) + ")";
    return std::string(act == "restart" ? "Restarting" : "Shutting down") + " in 15 seconds";
}

}  // namespace

void register_device_tools(Registry& r) {
    r.add({"get_brightness", "Get the screen brightness.", schema_object(json::object()), Tier::Safe,
           [](const json&) { return brightness(json::object()); }, nullptr});

    r.add({"set_brightness", "Set screen brightness (0-100), or change it relatively with delta.",
           schema_object({{"level", prop_int("Absolute 0-100")}, {"delta", prop_int("Relative change")}}), Tier::Safe,
           [](const json& a) -> std::string {
               if (!a.contains("level") && !a.contains("delta")) return "Error: give either level or delta";
               return brightness(a);
           },
           nullptr});

    r.add({"get_radios", "Report whether Wi-Fi and Bluetooth are on.", schema_object(json::object()), Tier::Safe,
           [](const json&) { return radios("", -1); }, nullptr});

    r.add({"set_radio", "Turn Wi-Fi or Bluetooth on or off.",
           schema_object({{"radio", prop_enum("Which radio", {"wifi", "bluetooth"})}, {"on", {{"type", "boolean"}}}}, {"radio", "on"}),
           Tier::Confirm,
           [](const json& a) -> std::string {
               const std::string k = a.value("radio", "");
               if ((k != "wifi" && k != "bluetooth") || !a.contains("on") || !a["on"].is_boolean()) return "Error: give radio and on";
               return radios(k, a["on"].get<bool>() ? 1 : 0);
           },
           [](const json& a) {
               return a.value("radio", "") == "wifi" ? std::string("Turn Wi-Fi off (cloud AI and downloads stop working)")
                                                     : std::string("Turn Bluetooth off (Bluetooth mice, keyboards and headsets disconnect)");
           },
           [](const json& a) { return a.contains("on") && a["on"].is_boolean() && a["on"].get<bool>(); }});

    r.add({"list_audio_outputs", "List speakers/headphones and which one is in use.", schema_object(json::object()), Tier::Safe,
           [](const json&) { return list_outputs(); }, nullptr});

    r.add({"set_audio_output", "Switch sound to another output device (speakers, headset...).",
           schema_object({{"name", prop_string("Part of the device name")}}, {"name"}), Tier::Moderate, set_output, nullptr});

    r.add({"list_app_volumes", "List apps that are playing audio and their volume.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               Com com;
               std::string out;
               for (const auto& s : app_sessions()) add_line(out, session_status(s));
               return out.empty() ? "No apps are using audio" : out;
           },
           nullptr});

    r.add({"set_app_volume", "Change the volume or mute of one app only.",
           schema_object({{"app", prop_string("App name, e.g. spotify")},
                          {"level", prop_int("Absolute 0-100")},
                          {"delta", prop_int("Relative change")},
                          {"mute", prop_enum("Mute or unmute", {"mute", "unmute"})}},
                         {"app"}),
           Tier::Safe, set_app_volume, nullptr});

    r.add({"dark_mode", "Check or switch Windows dark mode.",
           schema_object({{"action", prop_enum("status, on, off or toggle", {"status", "on", "off", "toggle"})}}, {"action"}), Tier::Safe,
           dark_mode, nullptr});

    r.add({"power_action", "Sleep, hibernate, shut down or restart this PC, or cancel a pending shutdown.",
           schema_object({{"action", prop_enum("Power action", {"sleep", "hibernate", "shutdown", "restart", "cancel"})}}, {"action"}),
           Tier::Confirm, power_action,
           [](const json& a) {
               const std::string act = a.value("action", "");
               if (act == "shutdown") return std::string("Shut down this PC in 15 seconds");
               if (act == "restart") return std::string("Restart this PC in 15 seconds");
               return "Put this PC to " + std::string(act == "hibernate" ? "hibernation" : "sleep") + " now";
           },
           [](const json& a) { return a.value("action", "") == "cancel"; }});
}

}  // namespace vc::tools
