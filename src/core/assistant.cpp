#include "core/assistant.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "agent/history.h"
#include "agent/memory.h"
#include "agent/routine_scheduler.h"
#include "agent/routines.h"
#include "agent/runner.h"
#include "agent/skills.h"
#include "core/frontend_ext.h"
#include "core/services.h"
#include "core/stop_command.h"
#include "platform/process.h"
#include "tools/capture_command.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
#include "tools/registry.h"
#ifdef _WIN32
#include "tools/teach_win.h"
#endif
#include "tools/timers.h"
#include "util.h"
#include "version.h"

namespace vc::core {
namespace {

// Uses config.ptt_bindings when the Config has it (A01's config migration); otherwise the legacy ptt_button field.
// Kept as a template so this file compiles both before and after A01 merges.
template <class C>
std::vector<platform::Binding> bindings_from_config(const C& c) {
    if constexpr (requires { c.ptt_bindings; }) {
        auto list = platform::Binding::parse_list(c.ptt_bindings);
        for (auto& b : list) b.suppress = c.suppress_default_action;
        return list;
    } else {
        std::vector<platform::Binding> list;
        auto add = [&](int mouse_button) {
            platform::Binding b;
            b.kind = platform::Binding::Kind::Mouse;
            b.mouse_button = mouse_button;  // 4 = x1 (Back), 5 = x2 (Forward)
            b.suppress = c.suppress_default_action;
            list.push_back(b);
        };
        if (c.ptt_button == "xbutton2") add(5);
        else if (c.ptt_button == "both") { add(4); add(5); }
        else add(4);
        return list;
    }
}

bool same_binding(const platform::Binding& a, const platform::Binding& b) {
    return a.kind == b.kind && a.mouse_button == b.mouse_button && a.key == b.key && a.modifiers == b.modifiers;
}

// Dictation bindings that do not collide with a command binding (the command binding wins).
std::vector<platform::Binding> dictation_from_config(const Config& c, const std::vector<platform::Binding>& commands) {
    std::vector<platform::Binding> out;
    for (auto& b : platform::Binding::parse_list(c.dictation_bindings)) {
        b.suppress = c.suppress_default_action;
        bool taken = false;
        for (const auto& cmd : commands) taken = taken || same_binding(b, cmd);
        if (!taken) out.push_back(b);
    }
    return out;
}

}  // namespace

struct Assistant::Impl {
    // One conversation with its own agent (own context). Several run concurrently; each has a card in the HUD.
    struct Session {
        int id = 0;
        std::unique_ptr<agent::Agent> agent;
        agent::RunContext ctx;            // active window when the conversation started
        std::atomic<bool> busy{false};    // transcribing or waiting for the agent
        std::atomic<bool> cancel{false};
        int messages = 0;                 // completed exchanges (UI thread)
        std::string last_transcript, last_answer;  // UI thread
    };

    Impl(Frontend& f, Config& c) : ui(f), cfg(c), svc(services()) {
        if (svc.make_speech) speech = svc.make_speech();
        if (svc.make_audio_source) audio_source = svc.make_audio_source();
        if (svc.make_audio_sink) audio_sink = svc.make_audio_sink();
        if (svc.make_provisioner) provision = svc.make_provisioner();
        if (svc.make_hotkeys) hotkeys = svc.make_hotkeys();
        tools::register_builtin_tools(registry);
        if (svc.make_typist) typist = svc.make_typist(registry);
        {   // plugin tools: JSON manifests in the tools folder (see docs/PLUGIN_TOOLS.md)
            auto rep = plugins::load_into(registry);
            for (auto& n : rep.loaded) log("plugin tool loaded: %s", n.c_str());
            for (auto& [file, why] : rep.errors) log("plugin tool rejected (%s): %s", file.c_str(), why.c_str());
        }
        push_hotkey_bindings();
        // A recording that ends by itself (Stop button, time limit) says on a card of its own where the file is.
        if (svc.capture.set_notify)
            svc.capture.set_notify([this](const tools::capture::Outcome& o) { ui.post([this, o] { show_capture(o); }); });
    }

    // ---- lifecycle

    void start() {
        if (quitting) return;
        if (init_thread.joinable()) init_thread.join();
        speech_ready = false;
        { std::lock_guard<std::mutex> lk(backend_mu); backend_text.clear(); }
        ui.speech_status(false, "");

        hardware = svc.detect_hardware ? svc.detect_hardware() : HardwareInfo{};
        log("hardware: %s", describe_hardware(hardware).c_str());

        // Backends that failed on an older app version get a fresh chance after an update.
        if (cfg.failed_backends_app_version != std::string(VC_VERSION_STRING)) {
            cfg.failed_backends.clear();
            cfg.failed_backends_app_version = VC_VERSION_STRING;
            save_config();
        }

        start_hotkeys();
        start_routine_triggers();
        tools::timers::start([this](const tools::timers::Alert& a) { ui.post([this, a] { show_alert(a); }); });
        mcp.reload();  // MCP servers from mcp.json connect in the background

        bool components = provision && provision->pack_installed(Backend::Cpu) && provision->stt_installed() &&
                          provision->tts_installed();
        if (cfg.setup_completed && components) {
            if (svc.host.launched_for_update)
                ui.toast(CardKind::Info, "Updated to v" + std::string(VC_VERSION_STRING), "Loading speech models...", 4);
            else
                ui.toast(CardKind::Info, "VoiceController is running", "Loading speech models...", 3);
            init_speech_async();
            return;
        }

        // Not set up yet (or something was deleted): download components with the front end's progress window.
        auto chain = plan_backends(hardware, cfg);
        if (svc.host.setup_progress) {
            svc.host.setup_progress(chain, [this](bool ok, std::vector<Backend> unavailable) {
                if (!ok || quitting) return;
                for (Backend b : unavailable) cfg.failed_backends.push_back(backend_name(b));
                save_config();
                init_speech_async();
                if (!cfg.setup_completed) ui.open_settings(true);
            });
            return;
        }
        // No progress UI available: provision silently in the background, then continue.
        init_speech_async();
        if (!cfg.setup_completed) ui.open_settings(true);
    }

    void shutdown() {
        if (shut_down) return;
        shut_down = true;
        quitting = true;
        if (svc.capture.set_notify) svc.capture.set_notify({});
        if (svc.capture.shutdown) svc.capture.shutdown();  // finishes the video file (quit, update, sign-out)
        tools::timers::stop();
#ifdef _WIN32
        teach::win::shutdown();  // discards a recording in progress
#endif
        mcp.stop();
        if (hotkeys) hotkeys->stop();
        scheduler.reset();
        if (audio_sink) audio_sink->stop();
        if (audio_source && audio_source->recording()) audio_source->stop();
        if (init_thread.joinable()) init_thread.join();
        for (auto& [id, s] : sessions) s->cancel = true;
        for (auto& [id, cancel] : alerts) *cancel = true;
        for (int i = 0; i < 100 && workers > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    void start_routine_triggers() {
        if (scheduler) return;
        scheduler = std::make_unique<routines::Scheduler>(registry, [this](const std::string& name, const std::string& report) {
            ui.post([this, name, report] { ui.toast(CardKind::Info, "Ran routine " + name, report, 6); });
        });
    }

    void apply_config() {
        if (audio_sink && (!cfg.tts_enabled || cfg.paused)) audio_sink->stop();
        if (cfg.paused && audio_source && audio_source->recording()) {  // whatever was being said is dropped
            audio_source->stop();
            ui.set_recording(false);
            ui.hide_listening();
        }
        push_hotkey_bindings();
    }

    void save_config() {
        if (svc.save_config) svc.save_config(cfg);
    }

    void push_hotkey_bindings() {
        auto all = bindings_from_config(cfg);
        dictation_bindings = dictation_from_config(cfg, all);
        all.insert(all.end(), dictation_bindings.begin(), dictation_bindings.end());
        if (cfg.paused) all.clear();  // nothing is watched, so the buttons do what they normally do
        if (hotkeys) hotkeys->set_bindings(all);
    }

    void start_hotkeys() {
        if (!hotkeys || hotkeys_started) return;
        std::string err;
        if (!hotkeys->start([this](bool down, const platform::Binding& which) { ptt_event(down, which); }, &err)) {
            log("hotkey listener failed to start: %s", err.c_str());
            if (svc.host.hook_failed) svc.host.hook_failed();
            ui.toast(CardKind::Error, "Mouse hook failed", "Push-to-talk is unavailable.", 6);
            return;
        }
        hotkeys_started = true;
    }

    // ---- input (any thread -> UI thread)

    void ptt_event(bool down, const platform::Binding& which) {
        ui.post([this, down, which] { on_ptt(down, which); });
    }

    void on_ptt(bool down, const platform::Binding& which) {
        if (down && cfg.paused) return;
        if (down) {
            bool was_speaking = audio_sink && audio_sink->playing();
            if (audio_sink) audio_sink->stop();  // barge-in: pressing the button interrupts speech
            if (audio_source && audio_source->recording()) return;
            if (!speech_ready) {
                ui.toast(CardKind::Info, "Still loading speech models...", "Try again in a moment.", 2.5);
                return;
            }
            bool dictate = false;
            for (const auto& b : dictation_bindings) dictate = dictate || same_binding(which, b);
            // A selected, idle conversation makes this recording a reply to it; otherwise it starts a new conversation.
            target_session = 0;
            std::string reply_hint;
            int sel = dictate ? 0 : ui.selected_card();
            if (sel > 0) {
                auto it = sessions.find(sel);
                if (it != sessions.end()) {
                    if (it->second->busy) {
                        ui.toast(CardKind::Info, "That conversation is still working",
                                 "Wait for its answer, or click it again to deselect and start a new message.", 4);
                        return;
                    }
                    target_session = sel;
                    reply_hint = "Replying to " + it->second->last_transcript;
                }
            }
            std::string err;
            if (!audio_source || !audio_source->start(&err)) {
                ui.toast(CardKind::Error, "Microphone error", err, 6);
                return;
            }
            if (!dictate) capture_foreground();
            press_dictation = dictate;
            press_time = std::chrono::steady_clock::now();
            press_binding = which;
            barged_in = was_speaking;
            ui.set_recording(true);
            if (dictate) ui.show_dictating();
            else ui.show_listening(reply_hint);
            return;
        }
        if (!audio_source || !audio_source->recording() || !same_binding(which, press_binding)) return;
        double held_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - press_time).count();
        auto samples = audio_source->stop();
        log("PTT released after %.0f ms, captured %.2f s of audio", held_ms, samples.size() / 16000.0);
        ui.set_recording(false);
        ui.hide_listening();
        if (held_ms < cfg.min_hold_ms) {
            // The click was swallowed; give the app the side-button click it would have had.
            if (cfg.suppress_default_action && hotkeys) hotkeys->replay(which);
            return;
        }
        if (press_dictation) dictate_clip(std::move(samples));
        else process_clip(std::move(samples));
    }

    // Dictation: transcribe locally and type into the focused window. No agent, no history, and the text is not logged.
    void dictate_clip(std::vector<float> samples) {
        if (cfg.debug_save_audio && svc.save_audio) svc.save_audio(samples, AudioSource::kSampleRate);
        if (!typist || samples.size() < (size_t)(AudioSource::kSampleRate / 5)) return;
        const std::uint64_t focus = typist->focus_id();  // where the user was when they let go
        ui.toast(CardKind::Transcribing, "Transcribing dictation...", "", 0);
        ++workers;
        std::thread([this, focus, samples = std::move(samples)] {
            init_worker_thread();
            {
                std::lock_guard<std::mutex> lk(dictation_mu);  // never interleave two dictations
                std::string text = speech ? speech->transcribe(samples) : std::string();
                if (!quitting) {
                    auto d = dictation::deliver(*typist, text, focus, &dictation_cursor);
                    log("dictation: result %d, %zu characters", (int)d.result, d.text.size());
                    ui.post([this, d] { show_dictation_result(d); });
                }
            }
            --workers;
        }).detach();
    }

    void show_dictation_result(const dictation::Delivery& d) {
        switch (d.result) {
        case dictation::Result::Typed:
            ui.toast(CardKind::Done, "Typed", d.text, 2);
            break;
        case dictation::Result::Toggled:
            ui.toast(CardKind::Info, "Nothing typed", "A toggle lasts until you let go: say what to type after it.", 4);
            break;
        case dictation::Result::Nothing: ui.toast(CardKind::Info, "Didn't catch that", "No speech detected.", 2.5); break;
        case dictation::Result::Password:
            ui.toast(CardKind::Error, "Password field", "Dictation never types into password fields.", 4);
            break;
        case dictation::Result::FocusChanged:
            ui.toast(CardKind::Error, "Nothing typed", "The focused window changed while transcribing.", 4);
            break;
        case dictation::Result::Failed: ui.toast(CardKind::Error, "Could not type", d.error, 5); break;
        }
    }

    void process_clip(std::vector<float> samples) {
        if (cfg.debug_save_audio && svc.save_audio) svc.save_audio(samples, AudioSource::kSampleRate);
        if (samples.size() < (size_t)(AudioSource::kSampleRate / 5)) return;  // < 0.2 s of audio

        bool is_reply = false;
        auto s = begin_session(&is_reply);
        session_card(s->id, CardKind::Transcribing, "Transcribing...", is_reply ? s->last_transcript : "",
                     is_reply ? "Your reply" : "");

        ++workers;
        std::thread([this, s, is_reply, interrupted = barged_in, samples = std::move(samples)] {
            init_worker_thread();
            auto t0 = std::chrono::steady_clock::now();
            std::string text = speech ? speech->transcribe(samples) : std::string();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            log("STT %lld ms: \"%s\"", (long long)ms, text.c_str());
            if (text.empty()) {
                ui.post([this, s, is_reply] {
                    s->busy = false;
                    if (!sessions.count(s->id)) return;
                    if (is_reply) {  // keep the conversation as it was
                        session_card(s->id, CardKind::Done, "Didn't catch that - try again", s->last_transcript,
                                     s->last_answer);
                    } else {
                        dismiss(s->id);
                        ui.toast(CardKind::Info, "Didn't catch that", "No speech detected.", 2.5);
                    }
                });
            } else {
                handle_text(s, text, is_reply, interrupted);
            }
            s->busy = false;
            --workers;
        }).detach();
    }

    // Picks the conversation for a new message: the reply target chosen at record time, or a brand-new conversation with
    // its own agent (and therefore its own context). Marks it busy and consumes the card selection.
    std::shared_ptr<Session> begin_session(bool* is_reply) {
        std::shared_ptr<Session> s;
        if (target_session) {
            auto it = sessions.find(target_session);
            if (it != sessions.end()) s = it->second;
        }
        *is_reply = s != nullptr;
        if (!s) {
            s = std::make_shared<Session>();
            s->id = ++next_session_id;
            s->agent = std::make_unique<agent::Agent>(cfg.max_tool_steps, registry);
            s->ctx = foreground;
            sessions[s->id] = s;
        }
        target_session = 0;
        set_selected_card(0);  // the selection has been used
        s->busy = true;
        s->cancel = false;
        return s;
    }

    void capture_foreground() {
        foreground = svc.capture_foreground ? svc.capture_foreground() : agent::RunContext{};
    }

    void submit_text(const std::string& text) {
        int sel = ui.selected_card();
        target_session = 0;
        if (sel > 0) {
            auto it = sessions.find(sel);
            if (it != sessions.end() && !it->second->busy) target_session = sel;
        }
        capture_foreground();
        bool is_reply = false;
        auto s = begin_session(&is_reply);
        session_card(s->id, CardKind::Thinking, "Thinking...", "", is_reply ? "Your reply" : "");
        ++workers;
        std::thread([this, s, text, is_reply] {
            init_worker_thread();
            handle_text(s, text, is_reply, false);
            s->busy = false;
            --workers;
        }).detach();
    }

    // UI thread: show/update the card of a conversation (ignored once it has been dismissed).
    void session_card(int id, CardKind kind, const std::string& status, const std::string& transcript = "",
                      const std::string& detail = "") {
        auto it = sessions.find(id);
        if (it == sessions.end()) return;
        Card c;
        c.id = id;
        c.kind = kind;
        c.status = status;
        c.transcript = transcript;
        c.detail = detail;
        c.messages = it->second->messages;
        ui.show_card(c);
    }

    void set_selected_card(int id) {
        if (auto* host = dynamic_cast<SelectionHost*>(&ui)) {
            host->set_selected_card(id);
        } else if (id == 0) {
            ui.clear_selection();
        }
    }

    void dismiss(int card_id) {
        auto it = sessions.find(card_id);
        if (it != sessions.end()) {
            int speaking_id = speaking_session.load();
            it->second->cancel = true;  // stops its agent loop / pending HTTP request
            log("conversation %d dismissed (speaking now: %d)", card_id, speaking_id);
            if (speaking_id == card_id && audio_sink) audio_sink->stop();  // stop its voice right away
            sessions.erase(it);
        }
        if (auto alert = alerts.find(card_id); alert != alerts.end()) {
            *alert->second = true;
            if (speaking_session.load() == card_id && audio_sink) audio_sink->stop();
            alerts.erase(alert);
        }
        ui.remove_card(card_id);
        if (ui.selected_card() == card_id) set_selected_card(0);
    }

    // UI thread: the spoken "stop". Cancels every running conversation and silences speech; their cards stay.
    void stop_all(int stop_id, bool is_reply) {
        for (auto& [id, s] : sessions) {
            if (id == stop_id || !s->busy) continue;
            s->cancel = true;
            session_card(id, CardKind::Info, "Stopped", s->last_transcript);
        }
        for (auto& [id, cancel] : alerts) *cancel = true;
        if (audio_sink) audio_sink->stop();
        log("stop command: cancelled running conversations");
        auto it = sessions.find(stop_id);
        if (it != sessions.end() && is_reply)  // "stop" said to an existing conversation: keep its card
            session_card(stop_id, CardKind::Info, "Stopped", it->second->last_transcript, it->second->last_answer);
        else
            dismiss(stop_id);
        ui.toast(CardKind::Info, "Stopped", "", 2.5);
    }

    void select(int card_id) {
        log("select(%d): known=%d currently_selected=%d", card_id, (int)sessions.count(card_id), ui.selected_card());
        if (!sessions.count(card_id)) return;
        int next = ui.selected_card() == card_id ? 0 : card_id;
        if (auto* host = dynamic_cast<SelectionHost*>(&ui)) {
            host->set_selected_card(next);
        } else if (next == 0) {
            ui.clear_selection();
        }
    }

    // Worker thread: transcript -> AI agent (tool-calling loop) -> card + spoken answer. One agent per conversation.
    void handle_text(std::shared_ptr<Session> s, const std::string& text, bool is_reply, bool interrupted_speech) {
        const int id = s->id;
        std::string quoted = "“" + text + "”";
        // "Stop" while something is running (or right after interrupting an answer) halts it instead of asking the AI.
        // With nothing running it is an ordinary request. (`workers` includes this thread.)
        // A screen recording: a bare "stop" ends it only when there is nothing else to stop ("stop everything" ends both).
        if (is_stop_command(text)) {
            const bool busy = interrupted_speech || workers.load() > 1;
            if (recording() && (!busy || is_stop_everything(text))) {
                const auto stopped = svc.capture.stop(0);
                if (busy) ui.post([this, s, id, is_reply, stopped] { stop_all(id, is_reply); show_capture(stopped); });
                else finish_capture(s, text, stopped);
                return;
            }
            if (busy) {
                ui.post([this, s, id, is_reply] { stop_all(id, is_reply); });
                return;
            }
        }
        // Screen capture commands are recognised here rather than left to the model, so that "screen record then do ..."
        // always stops the recording again.
        using Capture = tools::capture::Command;
        Capture capture = svc.capture.record ? tools::capture::parse_command(text) : Capture{};
        if (capture.kind == Capture::Kind::Stop && !recording()) capture = {};  // perhaps "stop watching what I do"
        if (capture.kind != Capture::Kind::None && capture.then.empty()) {
            run_capture(s, text, quoted, capture);
            return;
        }
        ui.post([this, s, id, quoted] {
            if (!sessions.count(id)) return;
            s->last_transcript = quoted;
            session_card(id, CardKind::Thinking, "Thinking...", quoted);
        });

        std::string key = svc.get_key ? svc.get_key(cfg.provider) : std::string();
        bool needs_key = cfg.provider != "ollama" && cfg.provider != "custom";
        if (needs_key && key.empty()) {
            ui.post([this, id, quoted] {
                session_card(id, CardKind::Error, "No API key set", quoted,
                             "Open Settings from the tray icon and add your key.");
            });
            return;
        }
        std::unique_ptr<agent::Provider> provider;
        if (svc.make_provider) provider = svc.make_provider(cfg.provider, cfg.base_url, cfg.model, key);
        if (!provider) {
            ui.post([this, id, quoted] {
                session_card(id, CardKind::Error, "Something went wrong", quoted, "No AI provider is configured.");
            });
            return;
        }

        auto started = std::chrono::steady_clock::now();
        history::Entry entry;
        entry.transcript = text;
        entry.provider = cfg.provider;
        entry.model = cfg.model;

        agent::RunHooks hooks;
        hooks.cancel = &s->cancel;
        hooks.on_tool = [this, id, quoted](const std::string&, const std::string& summary) {
            ui.post([this, id, quoted, summary] { session_card(id, CardKind::Running, "Running", quoted, summary); });
        };
        hooks.on_tool_result = [&entry](const std::string& summary, const std::string& res) {
            entry.tools.push_back({summary, res});
        };
        hooks.confirm = [this, id](const std::string& what) { return confirm_action(id, what); };

        // "... then do ...": capture first, run the actions like any request, and always end a recording afterwards.
        std::string request = text, captured;
        RecordingGuard guard{svc.capture.stop, 0};
        if (capture.kind != Capture::Kind::None) {
            const auto first = start_capture(s, quoted, capture);
            if (!first.ok) {
                finish_capture(s, text, first);
                return;
            }
            guard.id = first.id;
            captured = first.message;
            request = capture.then;
        }

        agent::RunContext ctx = s->ctx;
        ctx.skills_text = skills::prompt_section(skills::load()) + memory::prompt_section() + routines::prompt_section();
        ctx.send_images_to_cloud = cfg.send_screenshots_to_cloud;
        ctx.select_tools = cfg.select_tools;
        if (!captured.empty())
            ctx.skills_text += "Already done for this request: " + captured + ".\n" +
                               (guard.id ? "The recording stops by itself when you finish; do not stop it.\n" : "");
        s->agent->set_max_steps(cfg.max_tool_steps);
        auto result = s->agent->run(*provider, request, ctx, hooks);

        if (!result.ok && result.rate_limited && cfg.fallback_to_local && cfg.provider != "ollama" && !s->cancel) {
            log("rate limited by %s; falling back to local Ollama (%s)", cfg.provider.c_str(), cfg.local_model.c_str());
            ui.post([this, id, quoted] {
                session_card(id, CardKind::Thinking, "Rate limited - using local model...", quoted);
            });
            std::unique_ptr<agent::Provider> local;
            if (svc.make_provider) local = svc.make_provider("ollama", cfg.local_base_url, cfg.local_model, "");
            if (local) {
                result = s->agent->run(*local, request, ctx, hooks);
                entry.provider = "ollama";
                entry.model = cfg.local_model;
            }
        }

        if (guard.id) {
            // Leave the outcome of the last action on screen for a moment before the video ends.
            for (int i = 0; i < 15 && !s->cancel && !quitting; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const auto stopped = guard.stop_now();
            captured = stopped.ok ? stopped.message : std::string();  // empty: already stopped some other way
        }
        const std::string saved = captured.empty() ? std::string() : "\n" + captured;

        if (result.error != "cancelled") {  // remember the exchange for the Conversations screen
            entry.duration_ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started)
                                    .count();
            entry.answer = result.ok ? result.answer : "";
            entry.error = result.ok ? "" : (result.error.empty() ? "The request failed" : result.error);
            history::add(entry);
            if (svc.host.history_changed) ui.post([this] { if (svc.host.history_changed) svc.host.history_changed(); });
        }

        if (!result.ok && result.error == "cancelled") {  // stopped by voice (a dismissed card is already gone)
            ui.post([this, id, quoted, saved] { session_card(id, CardKind::Info, "Stopped", quoted, saved); });
        }
        if (result.ok) {
            std::string ans = result.answer + saved;
            ui.post([this, s, id, quoted, ans] {
                if (!sessions.count(id)) return;
                s->messages++;
                s->last_answer = ans;
                session_card(id, CardKind::Done, "Done", quoted, ans);
            });
            if (cfg.tts_enabled && !s->cancel) speak(result.answer, s);
        } else if (result.error != "cancelled") {
            std::string err = result.error + saved;
            std::string head = result.rate_limited ? "Rate limit reached - try again shortly" : "Something went wrong";
            ui.post([this, s, id, quoted, err, head] {
                if (!sessions.count(id)) return;
                s->last_answer = err;
                session_card(id, CardKind::Error, head, quoted, err);
            });
        }
    }

    // ---- screen capture

    // Ends the recording this request started, however the request ends.
    struct RecordingGuard {
        std::function<tools::capture::Outcome(int)> stop;
        int id = 0;
        tools::capture::Outcome stop_now() {
            const int i = std::exchange(id, 0);
            return i && stop ? stop(i) : tools::capture::Outcome{};
        }
        ~RecordingGuard() { stop_now(); }
    };

    bool recording() const { return svc.capture.recording && svc.capture.recording(); }

    // Worker thread: screenshot or start of a recording.
    tools::capture::Outcome start_capture(const std::shared_ptr<Session>& s, const std::string& quoted,
                                          const tools::capture::Command& c) {
        const int id = s->id;
        ui.post([this, id, quoted] { session_card(id, CardKind::Running, "Running", quoted, "Capturing the screen"); });
        const bool record = c.kind == tools::capture::Command::Kind::Record;
        auto out = record ? svc.capture.record(c.args, &s->cancel) : svc.capture.screenshot(c.args, &s->cancel);
        log("%s: %s", record ? "screen recording" : "screenshot", out.ok ? "started/saved" : out.message.c_str());
        return out;
    }

    // Worker thread: a capture command without "then do ...".
    void run_capture(const std::shared_ptr<Session>& s, const std::string& text, const std::string& quoted,
                     const tools::capture::Command& c) {
        using Kind = tools::capture::Command::Kind;
        if (c.kind == Kind::Stop) finish_capture(s, text, svc.capture.stop(0));
        else if (c.kind == Kind::OpenLast) finish_capture(s, text, svc.capture.open_last(c.args.value("kind", "any")));
        else finish_capture(s, text, start_capture(s, quoted, c));
    }

    // Worker thread: the card (and history entry) of a request that was only a capture command. Nothing is spoken, which
    // would end up in the recording.
    void finish_capture(const std::shared_ptr<Session>& s, const std::string& text, const tools::capture::Outcome& o) {
        history::Entry entry;
        entry.transcript = text;
        entry.answer = o.ok ? o.message : "";
        entry.error = o.ok ? "" : o.message;
        history::add(entry);
        ui.post([this, s, text, o] {
            if (svc.host.history_changed) svc.host.history_changed();
            if (!sessions.count(s->id)) return;
            s->last_transcript = "\xe2\x80\x9c" + text + "\xe2\x80\x9d";
            s->last_answer = o.message;
            s->messages++;
            session_card(s->id, o.ok ? CardKind::Done : CardKind::Error, o.title, s->last_transcript, o.message);
        });
    }

    // UI thread: news of a recording that no conversation is waiting for.
    void show_capture(const tools::capture::Outcome& o) {
        if (quitting) return;
        Card c;
        c.id = ++next_session_id;  // never a conversation's id
        c.kind = o.ok ? CardKind::Done : CardKind::Error;
        c.status = o.title;
        c.detail = o.message;
        ui.show_card(c);
    }

    void speak(const std::string& text, const std::shared_ptr<Session>& s) {
        if (!speech || !audio_sink) return;
        if (!speech->tts_ready() || quitting || (audio_source && audio_source->recording()) || s->cancel) return;
        std::lock_guard<std::mutex> lk(tts_mu);  // answers from different conversations are spoken one at a time
        if ((audio_source && audio_source->recording()) || quitting || s->cancel) return;  // dismissed/recording while waiting
        std::vector<float> audio;
        int rate = 0;
        if (!speech->synthesize(text, cfg.tts_speaker, (float)cfg.tts_speed, audio, rate)) return;
        if ((audio_source && audio_source->recording()) || s->cancel) return;
        speaking_session = s->id;
        log("TTS playback started for conversation %d (%.1f s of audio)", s->id, audio.size() / (double)rate);
        audio_sink->play(audio, rate, &s->cancel);  // ends early if the card is dismissed
        speaking_session = 0;
        log("TTS playback ended for conversation %d (dismissed=%d)", s->id, s->cancel.load() ? 1 : 0);
    }

    // UI thread: a timer or reminder went off. It gets its own card (a toast would be replaced by the next notice),
    // then sounds and is read out.
    void show_alert(const tools::timers::Alert& a) {
        if (quitting) return;
        const int id = ++next_session_id;  // never a conversation's id; dismiss() knows the difference
        Card c;
        c.id = id;
        c.kind = CardKind::Info;
        c.status = a.title;
        c.detail = a.text + "\nSay \"snooze\" to hear it again later.";
        c.sticky = true;
        ui.show_card(c);
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        alerts[id] = cancel;
        ++workers;
        std::thread([this, id, cancel, spoken = a.title + ". " + a.text, voice = cfg.tts_enabled] {
            init_worker_thread();
            sound_alert(id, *cancel, spoken, voice);
            --workers;
        }).detach();
    }

    // Worker thread. The chime does not wait for the voice, which may still be loading (or never load).
    void sound_alert(int id, const std::atomic<bool>& cancel, const std::string& text, bool voice) {
        if (!audio_sink) return;
        const auto stopped = [&] { return quitting.load() || cancel.load(); };
        const auto recording = [&] { return audio_source && audio_source->recording(); };
        const auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); };
        // One sound at a time, never into the microphone.
        const auto when_quiet = [&](const std::function<void()>& play) {
            while (recording() && !stopped()) pause();
            std::lock_guard<std::mutex> lk(tts_mu);
            while (recording() && !stopped()) pause();
            if (stopped()) return;
            speaking_session = id;
            play();
            speaking_session = 0;
        };
        when_quiet([&] { audio_sink->play(tools::timers::chime(22050), 22050, &cancel); });
        if (!voice || !speech) return;
        // Right after a start the voice takes a moment, and that is when missed reminders are announced.
        for (int i = 0; i < 300 && !speech_ready && !stopped(); ++i) pause();
        when_quiet([&] {
            std::vector<float> audio;
            int rate = 0;
            if (speech_ready && speech->tts_ready() && speech->synthesize(text, cfg.tts_speaker, (float)cfg.tts_speed, audio, rate) &&
                !stopped() && !recording())
                audio_sink->play(audio, rate, &cancel);
        });
    }

    // Worker thread: ask the user on the UI thread and block for the answer (denied on timeout).
    // Confirmations from concurrent conversations are shown one at a time.
    bool confirm_action(int session_id, const std::string& description) {
        std::lock_guard<std::mutex> lk(confirm_mu);
        if (quitting) return false;
        ui.post([this, session_id, description] {
            if (sessions.count(session_id))
                session_card(session_id, CardKind::Info, "Waiting for your confirmation", "", description);
            else
                ui.toast(CardKind::Info, "Waiting for your confirmation", description, 0);
        });
        return ui.confirm(description);
    }

    // ---- speech init

    void init_speech_async() {
        if (init_thread.joinable()) init_thread.join();
        init_thread = std::thread([this] {
            init_worker_thread();

            // A crash while a GPU backend was initialising leaves a marker: treat that backend as failed.
            if (!cfg.backend_attempt.empty()) {
                log("previous launch died while starting backend '%s'; marking it failed", cfg.backend_attempt.c_str());
                cfg.failed_backends.push_back(cfg.backend_attempt);
                cfg.backend_attempt.clear();
                save_config();
            }
            auto chain = plan_backends(hardware, cfg);

            // Repair/refresh: fetch any missing runtime pack or model (silent when everything is already present).
            std::atomic<bool> never{false};
            EnsureOutcome ens;
            if (provision) {
                ens = provision->ensure_all(chain, [this](const std::string& what, double f) {
                    char pct[32] = "";
                    if (f >= 0) snprintf(pct, sizeof(pct), "  %.0f%%", f * 100);
                    std::string w = what + pct;
                    ui.post([this, w] { ui.toast(CardKind::Info, "Setting up speech", w, 0); });
                }, &quitting, &never);
            } else {
                ens.ok = true;
            }
            for (Backend b : ens.unavailable) {
                cfg.failed_backends.push_back(backend_name(b));
                chain = plan_backends(hardware, cfg);
            }

            chain = plan_backends(hardware, cfg);
            run_benchmarks_if_needed(chain);
            chain = order_by_bench(chain, cfg);

            Backend first = chain.empty() ? Backend::Cpu : chain.front();
            if (provision) {
                for (Backend b : chain)
                    if (provision->pack_installed(b)) { first = b; break; }
            }
            if (first != Backend::Cpu) { cfg.backend_attempt = backend_name(first); save_config(); }

            SpeechInitResult r;
            if (speech) r = speech->init(chain, cfg.tts_enabled);
            else r.error = "speech engine unavailable";

            for (Backend b : r.newly_failed) cfg.failed_backends.push_back(backend_name(b));
            cfg.backend_attempt.clear();
            if (r.ok) cfg.last_backend = backend_name(r.backend);
            save_config();

            if (r.needs_restart && !quitting) {
                log("backend failed after load; relaunching to try the next one");
                ui.post([this] { if (svc.host.relaunch) svc.host.relaunch(); });
                return;
            }
            ui.post([this, r] {
                if (quitting) return;
                if (!r.ok) {
                    ui.speech_status(false, "unavailable");
                    ui.toast(CardKind::Error, "Speech engine failed", r.error + " - use tray > Repair downloads", 10);
                    return;
                }
                speech_ready = true;
                log("APP READY: backend=%s", backend_name(r.backend));
                std::string gpu = hardware.best() ? hardware.best()->name : "";
                std::string text = std::string("Parakeet STT on ") + backend_label(r.backend);
                if (r.backend != Backend::Cpu && !gpu.empty()) text += " (" + gpu + ")";
                { std::lock_guard<std::mutex> lk(backend_mu); backend_text = text; }
                ui.speech_status(true, text);
                if (cfg.paused) ui.toast(CardKind::Info, "Paused", "Resume it from the tray icon menu.", 4);
                else ui.toast(CardKind::Info, "Ready", "Hold the mouse side button and speak.  " + text, 4);
            });
        });
    }

    // Auto mode only: measure each candidate backend once (in a child process, so a crashing GPU driver cannot take the
    // app down and so each gets a clean runtime) and remember the results for this hardware + app version.
    void run_benchmarks_if_needed(const std::vector<Backend>& chain) {
        if (cfg.backend_override != "auto") return;
        bool has_gpu_candidate = false;
        for (Backend b : chain)
            if (b != Backend::Cpu && provision && provision->pack_installed(b)) has_gpu_candidate = true;
        if (!has_gpu_candidate) return;

        // speed depends on hardware + runtime, not the app version
        std::string key = (hardware.best() ? hardware.best()->name : std::string("none")) + "|sherpa-" +
                          (provision ? provision->runtime_version() : std::string("2.0.4"));
        if (cfg.bench_key == key && cfg.bench_ms.count("cpu")) return;

        ui.post([this] {
            ui.toast(CardKind::Info, "Optimizing for your hardware",
                     "One-time speed test of the available speech engines...", 0);
        });
        cfg.bench_ms.clear();
        cfg.bench_key = key;
        std::vector<Backend> todo;
        for (Backend b : chain)
            if (b != Backend::Cpu && provision && provision->pack_installed(b)) todo.push_back(b);
        todo.push_back(Backend::Cpu);
        for (Backend b : todo) {
            if (quitting) return;
            platform::ProcessOptions opts;
            opts.timeout_ms = 120000;
            opts.max_output = 400;
            platform::ProcessResult r;
            if (svc.run_process)
                r = svc.run_process({narrow(exe_path().wstring()), "--bench", backend_name(b)}, opts);
            auto pos = r.output.find("BENCH_MS ");
            if (pos != std::string::npos) {
                double ms = atof(r.output.c_str() + pos + 9);
                cfg.bench_ms[backend_name(b)] = ms;
                log("benchmark %s: %.0f ms", backend_name(b), ms);
            } else {
                log("benchmark %s failed (%s): %s", backend_name(b), r.timed_out ? "timeout" : "error",
                    r.output.c_str());
                if (b != Backend::Cpu) cfg.failed_backends.push_back(backend_name(b));
            }
        }
        save_config();
    }

    // ---- helpers

    float mic_level() const { return audio_source ? audio_source->level() : 0.f; }

    bool idle() const {
        return workers.load() == 0 && !recording() && !(audio_source && audio_source->recording()) &&
               !(audio_sink && audio_sink->playing());
    }

    std::string get_backend_text() const {
        std::lock_guard<std::mutex> lk(backend_mu);
        return backend_text;
    }

    Frontend& ui;
    Config& cfg;
    Services svc;

    std::unique_ptr<SpeechBackend> speech;
    std::unique_ptr<AudioSource> audio_source;
    std::unique_ptr<AudioSink> audio_sink;
    std::unique_ptr<Provisioner> provision;
    std::unique_ptr<platform::HotkeyListener> hotkeys;
    std::unique_ptr<dictation::Typist> typist;
    std::vector<platform::Binding> dictation_bindings;  // UI thread
    bool press_dictation = false;                       // the current recording is a dictation
    std::mutex dictation_mu;
    dictation::Cursor dictation_cursor;                 // guarded by dictation_mu
    bool hotkeys_started = false;
    bool shut_down = false;

    tools::Registry registry;
    std::unique_ptr<routines::Scheduler> scheduler;  // after registry: destroyed first
    mcp::Manager mcp{registry};  // after registry: stopped before it goes away
    HardwareInfo hardware;

    std::thread init_thread;
    std::atomic<bool> speech_ready{false};
    std::atomic<bool> quitting{false};
    mutable std::mutex backend_mu;
    std::string backend_text;

    std::map<int, std::shared_ptr<Session>> sessions;  // UI thread only
    std::map<int, std::shared_ptr<std::atomic<bool>>> alerts;  // timer alert cards -> stop their sound (UI thread)
    int next_session_id = 0;
    int target_session = 0;       // conversation the current recording replies to (0 = new)
    bool barged_in = false;       // the current recording interrupted a spoken answer
    std::atomic<int> workers{0};  // running conversation threads
    std::mutex tts_mu, confirm_mu;
    std::atomic<int> speaking_session{0};  // conversation whose answer is being spoken right now
    agent::RunContext foreground;
    std::chrono::steady_clock::time_point press_time;
    platform::Binding press_binding;
};

Assistant::Assistant(Frontend& ui, Config& cfg) : impl_(std::make_unique<Impl>(ui, cfg)) {}

Assistant::~Assistant() {
    if (impl_) impl_->shutdown();
}

void Assistant::start() { impl_->start(); }

void Assistant::shutdown() { impl_->shutdown(); }

void Assistant::apply_config() { impl_->apply_config(); }

void Assistant::ptt_event(bool down, const platform::Binding& which) { impl_->ptt_event(down, which); }

void Assistant::dismiss(int card_id) { impl_->dismiss(card_id); }

void Assistant::select(int card_id) { impl_->select(card_id); }

void Assistant::submit_text(const std::string& text) { impl_->submit_text(text); }

float Assistant::mic_level() const { return impl_->mic_level(); }

bool Assistant::idle() const { return impl_->idle(); }

bool Assistant::speech_ready() const { return impl_->speech_ready.load(); }

std::string Assistant::backend_text() const { return impl_->get_backend_text(); }

tools::Registry& Assistant::registry() { return impl_->registry; }
void Assistant::reload_mcp() { impl_->mcp.reload(); }

platform::HotkeyListener& Assistant::hotkeys() { return *impl_->hotkeys; }

}  // namespace vc::core
