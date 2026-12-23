#include "linux/pulse_linux.h"

#ifdef VC_HAVE_PULSE
#include <dlfcn.h>
#include <pulse/pulseaudio.h>

#include <chrono>
#include <cmath>
#endif

namespace vc::tools::uniximpl {
namespace {

const char* kNoPulse = "Error: no sound server (PulseAudio or PipeWire) is available";

#ifdef VC_HAVE_PULSE

#define VC_PA_FUNCTIONS(X)                                                                                         \
    X(pa_mainloop_new) X(pa_mainloop_free) X(pa_mainloop_get_api) X(pa_mainloop_prepare) X(pa_mainloop_poll)       \
    X(pa_mainloop_dispatch) X(pa_context_new) X(pa_context_connect) X(pa_context_get_state)                        \
    X(pa_context_disconnect) X(pa_context_unref) X(pa_operation_get_state) X(pa_operation_unref)                   \
    X(pa_context_get_server_info) X(pa_context_get_sink_info_list) X(pa_context_get_sink_info_by_name)             \
    X(pa_context_set_sink_volume_by_name) X(pa_context_set_sink_mute_by_name) X(pa_context_set_default_sink)       \
    X(pa_context_get_sink_input_info_list) X(pa_context_get_sink_input_info) X(pa_context_set_sink_input_volume)   \
    X(pa_context_set_sink_input_mute) X(pa_context_move_sink_input_by_name) X(pa_cvolume_max) X(pa_cvolume_scale)  \
    X(pa_cvolume_set) X(pa_proplist_gets)

struct Api {
#define VC_PA_MEMBER(f) decltype(&::f) f = nullptr;
    VC_PA_FUNCTIONS(VC_PA_MEMBER)
#undef VC_PA_MEMBER
    bool ok = false;
};

const Api& api() {
    static const Api a = [] {
        Api x;
        void* lib = dlopen("libpulse.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return x;
        x.ok = true;
#define VC_PA_LOAD(f)                                           \
    x.f = reinterpret_cast<decltype(x.f)>(dlsym(lib, #f));      \
    if (!x.f) x.ok = false;
        VC_PA_FUNCTIONS(VC_PA_LOAD)
#undef VC_PA_LOAD
        return x;
    }();
    return a;
}

// One short-lived connection per call; every wait has a deadline so a stuck server cannot hang a conversation.
struct Pulse {
    const Api& pa = api();
    pa_mainloop* loop = nullptr;
    pa_context* ctx = nullptr;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool ready = false;

    Pulse() {
        if (!pa.ok) return;
        loop = pa.pa_mainloop_new();
        if (!loop) return;
        ctx = pa.pa_context_new(pa.pa_mainloop_get_api(loop), "VoiceController");
        if (!ctx || pa.pa_context_connect(ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) return;
        while (pump()) {
            const pa_context_state_t s = pa.pa_context_get_state(ctx);
            if (s == PA_CONTEXT_READY) { ready = true; break; }
            if (s == PA_CONTEXT_FAILED || s == PA_CONTEXT_TERMINATED) break;
        }
    }
    ~Pulse() {
        if (ctx) {
            pa.pa_context_disconnect(ctx);
            pa.pa_context_unref(ctx);
        }
        if (loop) pa.pa_mainloop_free(loop);
    }
    Pulse(const Pulse&) = delete;
    Pulse& operator=(const Pulse&) = delete;

    bool pump() {
        if (std::chrono::steady_clock::now() > deadline) return false;
        return pa.pa_mainloop_prepare(loop, 100 * 1000) >= 0 && pa.pa_mainloop_poll(loop) >= 0 &&
               pa.pa_mainloop_dispatch(loop) >= 0;
    }
    bool wait(pa_operation* op) {
        if (!op) return false;
        bool done = false;
        while (pa.pa_operation_get_state(op) == PA_OPERATION_RUNNING && pump()) {}
        done = pa.pa_operation_get_state(op) == PA_OPERATION_DONE;
        pa.pa_operation_unref(op);
        return done;
    }
};

void on_success(pa_context*, int success, void* data) { *static_cast<bool*>(data) = success != 0; }

struct Sink {
    std::string name, description;
    pa_cvolume volume{};
    bool muted = false, found = false;
};

void on_sink(pa_context*, const pa_sink_info* i, int eol, void* data) {
    if (eol || !i) return;
    static_cast<std::vector<Sink>*>(data)->push_back(
        {i->name ? i->name : "", i->description ? i->description : "", i->volume, i->mute != 0, true});
}

void on_server(pa_context*, const pa_server_info* i, void* data) {
    if (i && i->default_sink_name) *static_cast<std::string*>(data) = i->default_sink_name;
}

std::string default_sink_name(Pulse& p) {
    std::string name;
    p.wait(p.pa.pa_context_get_server_info(p.ctx, on_server, &name));
    return name;
}

Sink default_sink(Pulse& p) {
    const std::string name = default_sink_name(p);
    std::vector<Sink> v;
    if (!name.empty()) p.wait(p.pa.pa_context_get_sink_info_by_name(p.ctx, name.c_str(), on_sink, &v));
    return v.empty() ? Sink{} : v.front();
}

int percent_of(const Api& pa, const pa_cvolume& v) {
    return static_cast<int>(std::lround(pa.pa_cvolume_max(&v) * 100.0 / PA_VOLUME_NORM));
}

// The new volume of every channel, keeping the balance between them.
pa_cvolume with_percent(const Api& pa, pa_cvolume v, int percent) {
    const auto target = static_cast<pa_volume_t>(std::lround(percent * static_cast<double>(PA_VOLUME_NORM) / 100.0));
    if (pa.pa_cvolume_max(&v) == PA_VOLUME_MUTED) pa.pa_cvolume_set(&v, v.channels, target);
    else pa.pa_cvolume_scale(&v, target);
    return v;
}

struct Input {
    uint32_t index = 0;
    std::string app;
    pa_cvolume volume{};
    bool muted = false;
};

void on_input(pa_context*, const pa_sink_input_info* i, int eol, void* data) {
    if (eol || !i) return;
    const Api& pa = api();
    Input in;
    in.index = i->index;
    in.volume = i->volume;
    in.muted = i->mute != 0;
    for (const char* key : {PA_PROP_APPLICATION_PROCESS_BINARY, PA_PROP_APPLICATION_NAME}) {
        const char* v = pa.pa_proplist_gets(i->proplist, key);
        if (v && *v) { in.app = v; break; }
    }
    const char* role = pa.pa_proplist_gets(i->proplist, PA_PROP_MEDIA_ROLE);
    if (role && std::string(role) == "event") in.app = "system sounds";
    if (in.app.empty()) in.app = i->name ? i->name : "unknown";
    static_cast<std::vector<Input>*>(data)->push_back(std::move(in));
}

#define VC_PULSE_OPEN(p) \
    Pulse p;             \
    if (!p.ready) return kNoPulse;

std::string read_volume(VolumeState& st) {
    VC_PULSE_OPEN(p)
    const Sink s = default_sink(p);
    if (!s.found) return "Error: no audio output device";
    st = {percent_of(p.pa, s.volume), s.muted, true};
    return "";
}

std::string set_volume(int percent) {
    VC_PULSE_OPEN(p)
    const Sink s = default_sink(p);
    if (!s.found) return "Error: no audio output device";
    const pa_cvolume v = with_percent(p.pa, s.volume, percent);
    bool ok = false;
    p.wait(p.pa.pa_context_set_sink_volume_by_name(p.ctx, s.name.c_str(), &v, on_success, &ok));
    return ok ? "" : "Error: could not set the system volume";
}

std::string set_mute(bool mute) {
    VC_PULSE_OPEN(p)
    const Sink s = default_sink(p);
    if (!s.found) return "Error: no audio output device";
    bool ok = false;
    p.wait(p.pa.pa_context_set_sink_mute_by_name(p.ctx, s.name.c_str(), mute, on_success, &ok));
    return ok ? "" : "Error: could not change mute";
}

std::string outputs(std::vector<AudioOutput>& out) {
    VC_PULSE_OPEN(p)
    const std::string def = default_sink_name(p);
    std::vector<Sink> v;
    if (!p.wait(p.pa.pa_context_get_sink_info_list(p.ctx, on_sink, &v))) return "Error: could not list the audio devices";
    for (const auto& s : v) out.push_back({s.name, s.description.empty() ? s.name : s.description, s.name == def});
    return "";
}

std::string set_output(const std::string& id) {
    VC_PULSE_OPEN(p)
    bool ok = false;
    p.wait(p.pa.pa_context_set_default_sink(p.ctx, id.c_str(), on_success, &ok));
    if (!ok) return "Error: the sound server did not switch the audio output";
    // Like Windows, sound that is already playing moves too (some streams refuse; that is fine).
    std::vector<Input> inputs;
    p.wait(p.pa.pa_context_get_sink_input_info_list(p.ctx, on_input, &inputs));
    for (const auto& i : inputs) {
        bool moved = false;
        p.wait(p.pa.pa_context_move_sink_input_by_name(p.ctx, i.index, id.c_str(), on_success, &moved));
    }
    return "";
}

std::string app_streams(std::vector<AppStream>& out) {
    VC_PULSE_OPEN(p)
    std::vector<Input> v;
    if (!p.wait(p.pa.pa_context_get_sink_input_info_list(p.ctx, on_input, &v))) return "Error: could not list the apps playing audio";
    for (const auto& i : v) out.push_back({i.app, std::to_string(i.index), percent_of(p.pa, i.volume), i.muted});
    return "";
}

std::string set_app_stream(const AppStream& s, int percent, int mute) {
    VC_PULSE_OPEN(p)
    const auto index = static_cast<uint32_t>(std::stoul(s.id));
    std::vector<Input> v;
    p.wait(p.pa.pa_context_get_sink_input_info(p.ctx, index, on_input, &v));
    if (v.empty()) return "Error: " + s.app + " stopped playing";
    bool ok = true;
    if (percent >= 0) {
        const pa_cvolume cv = with_percent(p.pa, v.front().volume, percent);
        ok = false;
        p.wait(p.pa.pa_context_set_sink_input_volume(p.ctx, index, &cv, on_success, &ok));
    }
    if (ok && mute >= 0) {
        ok = false;
        p.wait(p.pa.pa_context_set_sink_input_mute(p.ctx, index, mute, on_success, &ok));
    }
    return ok ? "" : "Error: could not change the volume of " + s.app;
}
#endif

}  // namespace

void add_pulse_audio(SystemBackend& b) {
#ifdef VC_HAVE_PULSE
    b.volume = read_volume;
    b.set_volume = set_volume;
    b.set_mute = set_mute;
    b.outputs = outputs;
    b.set_output = set_output;
    b.app_streams = app_streams;
    b.set_app_stream = set_app_stream;
#else
    // Built without the libpulse headers.
    b.volume = [](VolumeState&) -> std::string { return kNoPulse; };
    b.set_volume = [](int) -> std::string { return kNoPulse; };
    b.set_mute = [](bool) -> std::string { return kNoPulse; };
#endif
}

}  // namespace vc::tools::uniximpl
