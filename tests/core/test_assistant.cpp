// Headless tests for core::Assistant: fake Frontend, provider, speech, audio, provisioner and hotkeys. No Windows
// headers are needed; temp paths are redirected with the existing set_*_for_tests hooks.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../test.h"
#include "agent/history.h"
#include "agent/skills.h"
#include "agent/types.h"
#include "core/assistant.h"
#include "core/frontend.h"
#include "core/frontend_ext.h"
#include "core/services.h"
#include "hw/backend_select.h"
#include "platform/hotkey.h"
#include "tools/plugins.h"
#include "tools/registry.h"
#include "tools/timers.h"
#include "version.h"

using namespace vc;

namespace {

struct FakeFrontend : core::Frontend, core::SelectionHost {
    struct Entry {
        core::Card card;
        long long deadline = 0;
    };
    std::deque<std::function<void()>> queue;
    std::mutex q_mu;
    std::condition_variable q_cv;

    std::map<int, Entry> cards;
    std::vector<core::Card> card_history;
    std::vector<int> removed;
    long long clock_ms = 0;
    int selected = 0;
    bool listening = false;
    std::string listening_hint;
    struct Toast {
        core::CardKind kind;
        std::string title, detail;
        double seconds;
    };
    std::vector<Toast> toasts;
    std::vector<std::pair<bool, std::string>> speech_status_calls;
    int open_settings_calls = 0;
    bool open_settings_first_run = false;
    bool recording = false;
    int recording_changes = 0;

    // confirm() runs on a worker thread; permits release it.
    std::mutex confirm_mu;
    std::condition_variable confirm_cv;
    int confirm_permits = 0;
    std::vector<std::string> confirm_descriptions;
    std::atomic<int> confirm_entered{0}, confirm_exited{0}, confirm_active{0}, confirm_max_active{0};

    void post(std::function<void()> fn) override {
        std::lock_guard<std::mutex> lk(q_mu);
        queue.push_back(std::move(fn));
        q_cv.notify_all();
    }
    void pump() {
        for (;;) {
            std::function<void()> fn;
            {
                std::lock_guard<std::mutex> lk(q_mu);
                if (queue.empty()) return;
                fn = std::move(queue.front());
                queue.pop_front();
            }
            fn();
        }
    }
    void show_card(const core::Card& card) override {
        card_history.push_back(card);
        Entry e;
        e.card = card;
        e.deadline = clock_ms + 3600 * 1000;
        cards[card.id] = e;
    }
    void remove_card(int id) override {
        removed.push_back(id);
        cards.erase(id);
        if (selected == id) selected = 0;
    }
    void show_listening(const std::string& reply_hint) override {
        listening = true;
        listening_hint = reply_hint;
    }
    void hide_listening() override { listening = false; }
    void toast(core::CardKind kind, const std::string& title, const std::string& detail, double seconds) override {
        toasts.push_back({kind, title, detail, seconds});
    }
    int selected_card() const override { return selected; }
    void clear_selection() override { selected = 0; }
    void set_selected_card(int id) override { selected = id; }
    void speech_status(bool ready, const std::string& text) override { speech_status_calls.push_back({ready, text}); }
    void open_settings(bool first_run) override {
        open_settings_calls++;
        open_settings_first_run = first_run;
    }
    void set_recording(bool r) override {
        recording = r;
        recording_changes++;
    }
    void set_selected_card_reset() { selected = 0; }
    bool confirm(const std::string& description) override {
        {
            std::lock_guard<std::mutex> lk(confirm_mu);
            confirm_descriptions.push_back(description);
            int now = ++confirm_active;
            if (now > confirm_max_active.load()) confirm_max_active = now;
            confirm_entered++;
        }
        std::unique_lock<std::mutex> lk(confirm_mu);
        confirm_cv.wait(lk, [this] { return confirm_permits > 0; });
        confirm_permits--;
        confirm_active--;
        confirm_exited++;
        confirm_cv.notify_all();
        return true;
    }
    void grant_confirm(int n) {
        std::lock_guard<std::mutex> lk(confirm_mu);
        confirm_permits += n;
        confirm_cv.notify_all();
    }
    std::vector<std::string> confirm_log() {
        std::lock_guard<std::mutex> lk(confirm_mu);
        return confirm_descriptions;
    }
    std::vector<int> expired_ids() const {
        std::vector<int> out;
        for (auto& [id, e] : cards)
            if (e.deadline != 0 && e.deadline <= clock_ms) out.push_back(id);
        return out;
    }
};

struct FakeSpeech : core::SpeechBackend {
    std::mutex mu;
    std::string transcript;
    core::SpeechInitResult init_result;
    std::atomic<int> init_calls{0};
    std::atomic<bool> ready_{false};
    bool tts_ready_ = true;
    bool synth_ok = true;
    bool want_tts_seen = false;
    std::vector<std::string> synth_texts;
    int synth_rate = 16000;
    FakeSpeech() {
        init_result.ok = true;
        init_result.backend = Backend::Cpu;
    }
    core::SpeechInitResult init(const std::vector<Backend>&, bool want_tts) override {
        init_calls++;
        want_tts_seen = want_tts;
        ready_ = init_result.ok;
        return init_result;
    }
    bool ready() const override { return ready_.load(); }
    bool tts_ready() const override { return tts_ready_; }
    Backend backend() const override { return init_result.backend; }
    std::string transcribe(const std::vector<float>&) override {
        std::lock_guard<std::mutex> lk(mu);
        return transcript;
    }
    bool synthesize(const std::string& text, int, float, std::vector<float>& out, int& rate) override {
        std::lock_guard<std::mutex> lk(mu);
        if (!synth_ok) return false;
        synth_texts.push_back(text);
        out.assign(1600, 0.1f);
        rate = synth_rate;
        return true;
    }
};

struct FakeAudioSource : core::AudioSource {
    std::atomic<bool> rec{false};
    bool start_ok = true;
    std::vector<float> samples;
    FakeAudioSource() : samples(4800, 0.f) {}
    bool start(std::string* error) override {
        if (!start_ok) {
            if (error) *error = "no mic";
            return false;
        }
        rec = true;
        return true;
    }
    std::vector<float> stop() override {
        rec = false;
        return samples;
    }
    float level() const override { return 0.25f; }
    bool recording() const override { return rec.load(); }
};

struct FakeAudioSink : core::AudioSink {
    std::mutex mu;
    std::condition_variable cv;
    bool playing_ = false;
    bool block = false;  // true: play() blocks until stop()/cancel (for the dismiss-stops-TTS test)
    int play_calls = 0, stop_calls = 0, cancel_count = 0;
    bool stop_requested = false;
    void play(const std::vector<float>&, int, const std::atomic<bool>* cancel) override {
        std::unique_lock<std::mutex> lk(mu);
        play_calls++;
        if (block) {
            playing_ = true;
            cv.notify_all();
            while (!stop_requested && !(cancel && cancel->load())) cv.wait_for(lk, std::chrono::milliseconds(5));
            stop_requested = false;
            if (cancel && cancel->load()) cancel_count++;
            playing_ = false;
        } else if (cancel && cancel->load()) {
            cancel_count++;
        }
        cv.notify_all();
    }
    void stop() override {
        std::lock_guard<std::mutex> lk(mu);
        stop_calls++;
        stop_requested = true;
        playing_ = false;
        cv.notify_all();
    }
    bool playing() const override {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(mu));
        return playing_;
    }
    bool is_playing() {
        std::lock_guard<std::mutex> lk(mu);
        return playing_;
    }
    int stop_count() {
        std::lock_guard<std::mutex> lk(mu);
        return stop_calls;
    }
};

struct FakeProvisioner : core::Provisioner {
    bool installed = true;
    bool ensure_ok = true;
    bool pack_installed(Backend) override { return installed; }
    bool stt_installed() override { return installed; }
    bool tts_installed() override { return installed; }
    core::EnsureOutcome ensure_all(const std::vector<Backend>&, const core::ProgressFn&, const std::atomic<bool>*,
                                   const std::atomic<bool>*) override {
        core::EnsureOutcome o;
        o.ok = ensure_ok;
        return o;
    }
    std::string runtime_version() const override { return "2.0.4"; }
};

struct FakeHotkeys : platform::HotkeyListener {
    platform::HotkeyListener::Callback cb;
    bool started = false;
    bool start_ok = true;
    std::vector<platform::Binding> bindings;
    std::vector<platform::Binding> replayed;
    bool start(Callback c, std::string* error) override {
        if (!start_ok) {
            if (error) *error = "hook failed";
            return false;
        }
        cb = std::move(c);
        started = true;
        return true;
    }
    void stop() override { started = false; }
    void set_bindings(const std::vector<platform::Binding>& b) override { bindings = b; }
    void capture(std::function<void(const platform::Binding&)> c) override {
        if (c) c(platform::Binding{});
    }
    void cancel_capture() override {}
    void replay(const platform::Binding& b) override { replayed.push_back(b); }
    void fire(bool down, const platform::Binding& b) {
        if (cb) cb(down, b);
    }
};

struct ProviderCtrl {
    struct Seen {
        std::string provider;
        std::vector<agent::Message> msgs;
    };
    std::mutex mu;
    std::condition_variable cv;
    bool hold = false;
    int active = 0, max_active = 0, calls = 0, cancelled = 0;
    std::vector<Seen> seen;
    std::function<agent::ChatResult(const std::string&, const std::vector<agent::Message>&,
                                    const std::vector<agent::ToolSpec>&, const std::atomic<bool>*)>
        handler;

    void set_hold(bool h) {
        std::lock_guard<std::mutex> lk(mu);
        hold = h;
        cv.notify_all();
    }
    int active_count() {
        std::lock_guard<std::mutex> lk(mu);
        return active;
    }
    int max_active_count() {
        std::lock_guard<std::mutex> lk(mu);
        return max_active;
    }
    int call_count() {
        std::lock_guard<std::mutex> lk(mu);
        return calls;
    }
    int cancelled_count() {
        std::lock_guard<std::mutex> lk(mu);
        return cancelled;
    }
    std::vector<Seen> snapshot() {
        std::lock_guard<std::mutex> lk(mu);
        return seen;
    }
};

struct FakeProvider : agent::Provider {
    FakeProvider(std::string id, ProviderCtrl* ctrl) : id_(std::move(id)), ctrl_(ctrl) {}
    std::string id() const override { return id_; }
    agent::ChatResult chat(const std::vector<agent::Message>& messages, const std::vector<agent::ToolSpec>& tools,
                           const std::atomic<bool>* cancel) override {
        std::function<agent::ChatResult(const std::string&, const std::vector<agent::Message>&,
                                        const std::vector<agent::ToolSpec>&, const std::atomic<bool>*)>
            h;
        {
            std::unique_lock<std::mutex> lk(ctrl_->mu);
            ctrl_->calls++;
            ctrl_->seen.push_back({id_, messages});
            ctrl_->active++;
            if (ctrl_->active > ctrl_->max_active) ctrl_->max_active = ctrl_->active;
            ctrl_->cv.notify_all();
            while (ctrl_->hold && !(cancel && cancel->load()))
                ctrl_->cv.wait_for(lk, std::chrono::milliseconds(5));
            if (cancel && cancel->load()) {
                ctrl_->active--;
                ctrl_->cancelled++;
                ctrl_->cv.notify_all();
                agent::ChatResult r;
                r.ok = false;
                r.error = "cancelled";
                return r;
            }
            h = ctrl_->handler;
        }
        agent::ChatResult r;
        if (h) {
            r = h(id_, messages, tools, cancel);
        } else {
            r.ok = true;
            r.text = "ok";
        }
        {
            std::lock_guard<std::mutex> lk(ctrl_->mu);
            ctrl_->active--;
            ctrl_->cv.notify_all();
        }
        return r;
    }
    agent::TestResult test() override { return {}; }

private:
    std::string id_;
    ProviderCtrl* ctrl_;
};

struct Env {
    Config cfg;
    std::filesystem::path dir;
    FakeFrontend ui;
    FakeSpeech* speech = nullptr;
    FakeAudioSource* source = nullptr;
    FakeAudioSink* sink = nullptr;
    FakeProvisioner* provisioner = nullptr;
    FakeHotkeys* hotkeys = nullptr;
    ProviderCtrl provider;
    HardwareInfo hw;

    std::atomic<int> save_calls{0}, relaunch_calls{0}, history_changed_calls{0}, hook_failed_calls{0};
    std::atomic<int> capture_calls{0};
    std::mutex key_mu;
    std::string key_value;
    std::vector<std::string> key_requests;

    std::mutex setup_mu;
    std::vector<Backend> setup_chain;
    std::function<void(bool, std::vector<Backend>)> setup_done;
    bool setup_called = false;

    explicit Env(const char* name) {
        dir = std::filesystem::temp_directory_path() / (std::string("vc_test_a04_") + name);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        history::set_storage_path_for_tests(dir / "conversations.json");
        skills::set_storage_path_for_tests(dir / "skills.json");
        tools::timers::set_storage_path_for_tests(dir / "timers.json");  // start() must not fire real reminders
        plugins::set_tools_dir_for_tests(dir / "tools");

        cfg.setup_completed = true;
        cfg.min_hold_ms = 0;
        cfg.tts_enabled = false;
        cfg.provider = "ollama";
        cfg.model = "test-model";
        cfg.max_tool_steps = 3;
        cfg.failed_backends_app_version = VC_VERSION_STRING;

        core::reset_services_for_tests();
        auto& s = core::services();
        s.make_speech = [this] {
            auto p = std::make_unique<FakeSpeech>();
            speech = p.get();
            return p;
        };
        s.make_audio_source = [this] {
            auto p = std::make_unique<FakeAudioSource>();
            source = p.get();
            return p;
        };
        s.make_audio_sink = [this] {
            auto p = std::make_unique<FakeAudioSink>();
            sink = p.get();
            return p;
        };
        s.make_provisioner = [this] {
            auto p = std::make_unique<FakeProvisioner>();
            provisioner = p.get();
            return p;
        };
        s.make_hotkeys = [this] {
            auto p = std::make_unique<FakeHotkeys>();
            hotkeys = p.get();
            return p;
        };
        s.make_provider = [this](const std::string& id, const std::string&, const std::string&, const std::string&) {
            return std::make_unique<FakeProvider>(id, &provider);
        };
        s.get_key = [this](const std::string& p) {
            std::lock_guard<std::mutex> lk(key_mu);
            key_requests.push_back(p);
            return key_value;
        };
        s.detect_hardware = [this] { return hw; };
        s.save_config = [this](const Config&) {
            save_calls++;
            return true;
        };
        s.run_process = [](const std::vector<std::string>&, const platform::ProcessOptions&) {
            return platform::ProcessResult{};
        };
        s.capture_foreground = [this] {
            capture_calls++;
            agent::RunContext ctx;
            ctx.foreground_title = "Test window";
            return ctx;
        };
        s.host.relaunch = [this] { relaunch_calls++; };
        s.host.history_changed = [this] { history_changed_calls++; };
        s.host.hook_failed = [this] { hook_failed_calls++; };
        s.host.setup_progress = [this](const std::vector<Backend>& chain,
                                       std::function<void(bool, std::vector<Backend>)> done) {
            std::lock_guard<std::mutex> lk(setup_mu);
            setup_chain = chain;
            setup_done = std::move(done);
            setup_called = true;
        };
    }
    ~Env() {
        history::set_storage_path_for_tests({});
        skills::set_storage_path_for_tests({});
        tools::timers::set_storage_path_for_tests({});
        plugins::set_tools_dir_for_tests({});
        core::reset_services_for_tests();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::unique_ptr<core::Assistant> make() { return std::make_unique<core::Assistant>(ui, cfg); }
    std::function<void(bool, std::vector<Backend>)> take_setup_done() {
        std::lock_guard<std::mutex> lk(setup_mu);
        return setup_done;
    }
    std::vector<std::string> keys() {
        std::lock_guard<std::mutex> lk(key_mu);
        return key_requests;
    }
};

template <class Pred>
bool wait_ui(FakeFrontend& ui, Pred pred, int timeout_ms = 4000) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        ui.pump();
        if (pred()) return true;
        if (std::chrono::steady_clock::now() >= end) return false;
        std::unique_lock<std::mutex> lk(ui.q_mu);
        if (!ui.queue.empty()) continue;
        ui.q_cv.wait_for(lk, std::chrono::milliseconds(5));
    }
}

bool has_role(const std::vector<agent::Message>& msgs, agent::Message::Role role, const std::string& content = "") {
    for (auto& m : msgs)
        if (m.role == role && (content.empty() || m.content == content)) return true;
    return false;
}

}  // namespace

TEST(assistant_ptt_card_sequence_and_history) {
    Env e("ptt");
    e.cfg.tts_enabled = true;
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>& msgs,
                            const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        if (!has_role(msgs, agent::Message::Role::Tool)) {
            agent::ToolCall c;
            c.id = "1";
            c.name = "echo_test";
            c.args = nlohmann::json::object();
            r.tool_calls.push_back(c);
        } else {
            r.text = "done answer";
        }
        return r;
    };
    auto a = e.make();
    tools::Tool t;
    t.name = "echo_test";
    t.description = "echo";
    t.parameters = tools::schema_object(nlohmann::json::object());
    t.tier = tools::Tier::Safe;
    t.run = [](const nlohmann::json&) { return std::string("echoed"); };
    a->registry().add(t);
    a->start();
    CHECK(wait_ui(e.ui, [&] { return a->speech_ready(); }));
    CHECK(e.speech->want_tts_seen);
    CHECK(e.hotkeys && e.hotkeys->started);
    auto binds = e.hotkeys ? e.hotkeys->bindings : std::vector<platform::Binding>{};
    CHECK(binds.size() == 1 && binds[0].kind == platform::Binding::Kind::Mouse && binds[0].mouse_button == 4 &&
          binds[0].suppress == e.cfg.suppress_default_action);
    CHECK(!binds.empty());

    platform::Binding b = binds[0];
    e.hotkeys->fire(true, b);
    CHECK(wait_ui(e.ui, [&] { return e.ui.listening; }));
    CHECK(e.ui.listening_hint.empty());
    CHECK(e.ui.recording && e.source->recording());
    e.speech->transcript = "hello";
    e.hotkeys->fire(false, b);
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done" && !e.sink->is_playing() && a->idle();
    }));
    CHECK(e.capture_calls >= 1);
    CHECK(e.ui.cards.size() == 1);
    const auto& done = e.ui.cards[1].card;
    CHECK(done.kind == core::CardKind::Done && done.transcript == "\xE2\x80\x9Chello\xE2\x80\x9D" &&
          done.detail == "done answer" && done.messages == 1);

    std::vector<core::CardKind> kinds;
    for (auto& c : e.ui.card_history)
        if (c.id == 1) kinds.push_back(c.kind);
    CHECK(kinds.size() == 4);
    if (kinds.size() == 4) {
        CHECK(kinds[0] == core::CardKind::Transcribing && kinds[1] == core::CardKind::Thinking &&
              kinds[2] == core::CardKind::Running && kinds[3] == core::CardKind::Done);
    }
    auto h = history::load();
    CHECK(h.size() == 1);
    if (h.size() == 1) {
        CHECK(h[0].transcript == "hello" && h[0].answer == "done answer" && h[0].provider == "ollama" &&
              h[0].model == "test-model" && h[0].error.empty());
    }
    CHECK(e.history_changed_calls >= 1);
}

TEST(assistant_reply_targets_selected_card_and_keeps_memory) {
    Env e("reply");
    int call = 0;
    e.provider.handler = [&call](const std::string&, const std::vector<agent::Message>&,
                                 const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        r.text = (++call == 1) ? "one" : "two";
        return r;
    };
    auto a = e.make();
    a->submit_text("first");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done" && a->idle();
    }));
    a->select(1);
    CHECK(e.ui.selected == 1);
    a->submit_text("second");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done" && e.ui.cards[1].card.messages == 2 &&
               a->idle();
    }));
    CHECK(e.ui.selected == 0);
    CHECK(e.ui.cards.size() == 1);
    CHECK(e.ui.cards[1].card.detail == "two");
    auto seen = e.provider.snapshot();
    CHECK(seen.size() == 2);
    if (seen.size() == 2) {
        CHECK(has_role(seen[1].msgs, agent::Message::Role::User, "first"));
        CHECK(has_role(seen[1].msgs, agent::Message::Role::Assistant, "one"));
        CHECK(has_role(seen[1].msgs, agent::Message::Role::User, "second"));
    }
    auto h = history::load();
    CHECK(h.size() == 2);
    if (h.size() == 2) {
        CHECK(h[0].transcript == "first" && h[0].answer == "one");
        CHECK(h[1].transcript == "second" && h[1].answer == "two");
    }
    // Selecting again toggles selection off.
    a->select(1);
    CHECK(e.ui.selected == 1);
    a->select(1);
    CHECK(e.ui.selected == 0);
}

TEST(assistant_two_concurrent_conversations) {
    Env e("concurrent");
    e.provider.set_hold(true);
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>& msgs,
                            const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        r.text = "answer:" + msgs.back().content;
        return r;
    };
    auto a = e.make();
    a->submit_text("a");
    a->submit_text("b");
    CHECK(wait_ui(e.ui, [&] { return e.provider.active_count() == 2; }));
    CHECK(e.ui.cards.size() == 2);
    CHECK(e.ui.cards[1].card.status == "Thinking..." && e.ui.cards[2].card.status == "Thinking...");
    e.provider.set_hold(false);
    CHECK(wait_ui(e.ui, [&] {
        return a->idle() && e.ui.cards.count(1) && e.ui.cards.count(2) && e.ui.cards[1].card.status == "Done" &&
               e.ui.cards[2].card.status == "Done";
    }));
    CHECK(e.provider.max_active_count() >= 2);
    CHECK(e.ui.cards[1].card.detail == "answer:a");
    CHECK(e.ui.cards[2].card.detail == "answer:b");
    auto h = history::load();
    CHECK(h.size() == 2);
}

TEST(assistant_confirm_serialised_across_conversations) {
    Env e("confirm");
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>& msgs,
                            const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        if (!has_role(msgs, agent::Message::Role::Tool)) {
            agent::ToolCall c;
            c.id = "c1";
            c.name = "confirm_test";
            c.args = nlohmann::json::object();
            r.tool_calls.push_back(c);
        } else {
            r.text = "approved";
        }
        return r;
    };
    auto a = e.make();
    tools::Tool t;
    t.name = "confirm_test";
    t.description = "risky";
    t.parameters = tools::schema_object(nlohmann::json::object());
    t.tier = tools::Tier::Confirm;
    t.run = [](const nlohmann::json&) { return std::string("ran"); };
    t.describe = [](const nlohmann::json&) { return std::string("Do risky thing"); };
    a->registry().add(t);
    a->submit_text("go 1");
    a->submit_text("go 2");
    CHECK(wait_ui(e.ui, [&] { return e.ui.confirm_entered.load() == 1; }));
    CHECK(wait_ui(e.ui, [&] { return e.provider.call_count() >= 2; }));
    e.ui.pump();
    CHECK(e.ui.confirm_max_active.load() == 1);
    CHECK(e.ui.confirm_active.load() == 1);
    bool saw_waiting = false;
    for (auto& c : e.ui.card_history)
        if (c.kind == core::CardKind::Info && c.status == "Waiting for your confirmation") saw_waiting = true;
    CHECK(saw_waiting);
    e.ui.grant_confirm(1);
    CHECK(wait_ui(e.ui, [&] { return e.ui.confirm_entered.load() == 2; }));
    CHECK(e.ui.confirm_max_active.load() == 1);
    e.ui.grant_confirm(1);
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.confirm_exited.load() == 2 && e.ui.cards.count(1) && e.ui.cards.count(2) &&
               e.ui.cards[1].card.status == "Done" && e.ui.cards[2].card.status == "Done" && a->idle();
    }));
    CHECK(e.ui.confirm_max_active.load() == 1);
    auto log = e.ui.confirm_log();
    CHECK(log.size() == 2 && log[0] == "Do risky thing" && log[1] == "Do risky thing");
    auto h = history::load();
    CHECK(h.size() == 2);
}

TEST(assistant_dismiss_cancels_agent_and_removes_card) {
    Env e("dismiss");
    e.provider.set_hold(true);
    auto a = e.make();
    a->submit_text("cancel me");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Thinking..." && e.provider.active_count() == 1;
    }));
    a->dismiss(1);
    CHECK(!e.ui.cards.count(1));
    {
        bool found = false;
        for (int id : e.ui.removed)
            if (id == 1) found = true;
        CHECK(found);
    }
    CHECK(wait_ui(e.ui, [&] { return a->idle(); }));
    CHECK(e.provider.cancelled_count() >= 1);
    CHECK(history::load().empty());
    for (auto& c : e.ui.card_history)
        if (c.id == 1) CHECK(c.kind != core::CardKind::Done);
}

TEST(assistant_stop_command_cancels_running_conversation) {
    Env e("stop");
    e.provider.set_hold(true);
    auto a = e.make();
    a->submit_text("long task");
    CHECK(wait_ui(e.ui, [&] { return e.provider.active_count() == 1; }));
    a->submit_text("Stop.");
    CHECK(wait_ui(e.ui, [&] { return a->idle() && e.ui.cards.count(1) && e.ui.cards[1].card.status == "Stopped"; }));
    CHECK(e.provider.cancelled_count() >= 1);
    CHECK(!e.ui.cards.count(2));  // the "stop" itself leaves no conversation behind
    CHECK(history::load().empty());
}

TEST(assistant_dismiss_stops_tts) {
    Env e("tts");
    e.cfg.tts_enabled = true;
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>&,
                            const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        r.text = "speak me";
        return r;
    };
    auto a = e.make();
    e.sink->block = true;
    a->submit_text("say hi");
    CHECK(wait_ui(e.ui, [&] {
        return e.sink && e.sink->is_playing() && e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done";
    }));
    {
        std::lock_guard<std::mutex> lk(e.speech->mu);
        CHECK(e.speech->synth_texts.size() == 1 && e.speech->synth_texts[0] == "speak me");
    }
    a->dismiss(1);
    CHECK(wait_ui(e.ui, [&] { return e.sink && !e.sink->is_playing() && a->idle(); }));
    CHECK(e.sink->stop_count() >= 1);
    {
        std::lock_guard<std::mutex> lk(e.sink->mu);
        CHECK(e.sink->cancel_count >= 1 && e.sink->play_calls == 1);
    }
    CHECK(!e.ui.cards.count(1));
}

TEST(assistant_one_hour_expiry_dismisses_card) {
    Env e("expiry");
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>&,
                            const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        r.ok = true;
        r.text = "ok";
        return r;
    };
    auto a = e.make();
    a->submit_text("old question");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done" && a->idle();
    }));
    CHECK(history::load().size() == 1);
    e.ui.clock_ms = 59 * 60 * 1000;
    CHECK(e.ui.expired_ids().empty());
    e.ui.clock_ms = 60 * 60 * 1000;
    auto expired = e.ui.expired_ids();
    CHECK(expired.size() == 1 && expired[0] == 1);
    for (int id : expired) a->dismiss(id);  // what the front end's expiry timer does
    CHECK(!e.ui.cards.count(1));
    a->submit_text("new question");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(2) && e.ui.cards[2].card.status == "Done" && a->idle();
    }));
    auto seen = e.provider.snapshot();
    CHECK(seen.size() == 2);
    if (seen.size() == 2) {
        CHECK(!has_role(seen[1].msgs, agent::Message::Role::User, "old question"));
        CHECK(has_role(seen[1].msgs, agent::Message::Role::User, "new question"));
        CHECK(seen[1].msgs.size() == 2);  // system + user only: fresh agent, no memory
    }
}

TEST(assistant_rate_limit_falls_back_to_local) {
    Env e("fallback");
    e.cfg.provider = "openai";
    e.cfg.model = "cloud-model";
    e.cfg.local_model = "local-model";
    e.cfg.local_base_url = "http://localhost:11434";
    e.cfg.fallback_to_local = true;
    e.key_value = "sk-test";
    std::atomic<int> cloud{0}, local{0};
    e.provider.handler = [&](const std::string& id, const std::vector<agent::Message>&,
                             const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
        agent::ChatResult r;
        if (id == "openai") {
            cloud++;
            r.ok = false;
            r.rate_limited = true;
            r.error = "429 Too Many Requests";
        } else {
            local++;
            r.ok = true;
            r.text = "local answer";
        }
        return r;
    };
    auto a = e.make();
    a->submit_text("hello");
    CHECK(wait_ui(e.ui, [&] {
        return e.ui.cards.count(1) && e.ui.cards[1].card.status == "Done" && a->idle();
    }));
    CHECK(cloud == 1 && local == 1);
    CHECK(e.ui.cards[1].card.detail == "local answer");
    bool saw_rate_limited = false;
    for (auto& c : e.ui.card_history)
        if (c.id == 1 && c.status == "Rate limited - using local model...") saw_rate_limited = true;
    CHECK(saw_rate_limited);
    auto h = history::load();
    CHECK(h.size() == 1);
    if (h.size() == 1) {
        CHECK(h[0].transcript == "hello" && h[0].answer == "local answer" && h[0].provider == "ollama" &&
              h[0].model == "local-model" && h[0].error.empty());
    }
    auto reqs = e.keys();
    CHECK(!reqs.empty() && reqs[0] == "openai");
}

TEST(assistant_records_error_and_missing_key) {
    {
        Env e("error");
        e.provider.handler = [](const std::string&, const std::vector<agent::Message>&,
                                const std::vector<agent::ToolSpec>&, const std::atomic<bool>*) {
            agent::ChatResult r;
            r.ok = false;
            r.error = "boom";
            return r;
        };
        auto a = e.make();
        a->submit_text("do bad");
        CHECK(wait_ui(e.ui, [&] {
            return e.ui.cards.count(1) && e.ui.cards[1].card.kind == core::CardKind::Error && a->idle();
        }));
        CHECK(e.ui.cards[1].card.status == "Something went wrong" && e.ui.cards[1].card.detail == "boom");
        auto h = history::load();
        CHECK(h.size() == 1);
        if (h.size() == 1) CHECK(h[0].error == "boom" && h[0].answer.empty());
    }
    {
        Env e("nokey");
        e.cfg.provider = "openai";
        e.key_value = "";
        auto a = e.make();
        a->submit_text("hi");
        CHECK(wait_ui(e.ui, [&] {
            return e.ui.cards.count(1) && e.ui.cards[1].card.kind == core::CardKind::Error && a->idle();
        }));
        CHECK(e.ui.cards[1].card.status == "No API key set");
        CHECK(e.provider.call_count() == 0);
        CHECK(history::load().empty());
    }
}

TEST(assistant_start_speech_and_crash_marker) {
    Env e("startup");
    e.cfg.tts_enabled = true;
    e.cfg.backend_attempt = "cuda";
    auto a = e.make();
    a->start();
    CHECK(wait_ui(e.ui, [&] {
        return a->speech_ready() && !e.ui.speech_status_calls.empty() && e.ui.speech_status_calls.back().first;
    }));
    CHECK(e.speech->init_calls == 1);
    CHECK(e.cfg.backend_attempt.empty());
    {
        bool failed = false;
        for (auto& b : e.cfg.failed_backends)
            if (b == "cuda") failed = true;
        CHECK(failed);
    }
    CHECK(e.save_calls >= 1);
    CHECK(a->backend_text() == "Parakeet STT on CPU");
    CHECK(e.ui.speech_status_calls.back().second == "Parakeet STT on CPU");
    bool ready_toast = false;
    for (auto& t : e.ui.toasts)
        if (t.kind == core::CardKind::Info && t.title == "Ready" && t.detail.find("Parakeet STT on CPU") != std::string::npos)
            ready_toast = true;
    CHECK(ready_toast);
    CHECK(e.hotkeys && e.hotkeys->started);
    CHECK(e.ui.recording == false);
    a->shutdown();
    CHECK(e.hotkeys && !e.hotkeys->started);
}

TEST(assistant_start_runs_setup_progress_when_not_set_up) {
    Env e("setup");
    e.cfg.setup_completed = false;
    auto a = e.make();
    a->start();
    CHECK(e.setup_called);
    CHECK(e.hotkeys && e.hotkeys->started);
    auto done = e.take_setup_done();
    CHECK(done != nullptr);
    CHECK(e.speech->init_calls == 0);
    if (done) done(true, {});
    CHECK(wait_ui(e.ui, [&] { return a->speech_ready() && a->idle(); }));
    CHECK(e.ui.open_settings_calls == 1 && e.ui.open_settings_first_run);
}

namespace {
struct TypedLog {
    std::mutex mu;
    std::string text;
    bool password = false;
    std::string get() {
        std::lock_guard<std::mutex> lk(mu);
        return text;
    }
};
struct FakeTypist : dictation::Typist {
    TypedLog* out;
    explicit FakeTypist(TypedLog* o) : out(o) {}
    std::uint64_t focus_id() override { return 1; }
    bool focus_is_password() override { return out->password; }
    bool type(const std::string& t, std::string*) override {
        std::lock_guard<std::mutex> lk(out->mu);
        out->text += t;
        return true;
    }
};
}  // namespace

TEST(assistant_dictation_types_without_the_agent) {
    Env e("dictation");
    TypedLog typed;
    core::services().make_typist = [&](tools::Registry&) { return std::make_unique<FakeTypist>(&typed); };
    e.cfg.dictation_bindings = "key:f13";
    auto a = e.make();
    a->start();
    CHECK(wait_ui(e.ui, [&] { return a->speech_ready(); }));
    CHECK(e.hotkeys && e.hotkeys->bindings.size() == 2);
    if (!e.hotkeys || e.hotkeys->bindings.size() != 2) return;
    platform::Binding d = e.hotkeys->bindings[1];
    e.speech->transcript = "hello new line world";
    e.hotkeys->fire(true, d);
    CHECK(wait_ui(e.ui, [&] { return e.ui.listening; }));
    e.hotkeys->fire(false, d);
    CHECK(wait_ui(e.ui, [&] { return !typed.get().empty() && a->idle(); }));
    CHECK(typed.get() == "Hello\nWorld ");
    CHECK(e.ui.cards.empty());
    CHECK(e.provider.call_count() == 0);
    CHECK(history::load().empty());

    // The command binding wins a clash: dictation is not registered on it.
    e.cfg.dictation_bindings = "mouse:x1";
    a->apply_config();
    CHECK(e.hotkeys->bindings.size() == 1);
}

TEST(assistant_pause_stops_watching_the_buttons) {
    Env e("pause");
    e.cfg.dictation_bindings = "key:f13";
    auto a = e.make();
    a->start();
    CHECK(wait_ui(e.ui, [&] { return a->speech_ready(); }));
    CHECK(e.hotkeys && e.hotkeys->bindings.size() == 2);
    if (!e.hotkeys || e.hotkeys->bindings.size() != 2) return;
    const platform::Binding b = e.hotkeys->bindings[0];

    e.cfg.paused = true;
    a->apply_config();
    CHECK(e.hotkeys->bindings.empty());
    e.hotkeys->fire(true, b);  // an event that was already on its way
    e.ui.pump();
    CHECK(!e.ui.listening);

    e.cfg.paused = false;
    a->apply_config();
    CHECK(e.hotkeys->bindings.size() == 2);
    a->shutdown();
}

#ifdef _WIN32
TEST(assistant_timer_alert_is_a_card_that_sounds_and_speaks) {
    Env e("alert");
    e.cfg.tts_enabled = true;
    auto a = e.make();
    tools::timers::Entry due;
    due.message = "water the plants";
    due.due_ms = tools::timers::now_ms();
    CHECK(tools::timers::add(due).entry.id > 0);
    a->start();
    CHECK(wait_ui(e.ui, [&] {
        std::lock_guard<std::mutex> lk(e.speech->mu);
        return !e.speech->synth_texts.empty();
    }));
    CHECK(e.speech->synth_texts[0] == "Reminder. water the plants");
    CHECK(e.ui.cards.size() == 1);
    if (e.ui.cards.size() != 1) return;
    const core::Card card = e.ui.cards.begin()->second.card;
    CHECK(card.sticky && card.status == "Reminder" && card.detail.find("water the plants") == 0);
    CHECK(wait_ui(e.ui, [&] {
        std::lock_guard<std::mutex> lk(e.sink->mu);
        return e.sink->play_calls >= 2;  // chime, then speech
    }));
    a->dismiss(card.id);
    CHECK(e.ui.cards.empty());
    a->shutdown();
}
#endif

// ---------------------------------------------------------------------------------------------------- screen capture

namespace {

// Stands in for the recorder: remembers what was asked, records nothing.
struct FakeCapture {
    std::mutex mu;
    std::vector<std::string> calls;
    std::atomic<bool> on{false};
    bool fail = false;
    tools::capture::Notify notify;

    void add(const std::string& s) {
        std::lock_guard<std::mutex> lk(mu);
        calls.push_back(s);
    }
    std::vector<std::string> log() {
        std::lock_guard<std::mutex> lk(mu);
        return calls;
    }
    void install() {
        auto& c = core::services().capture;
        c = {};
        c.screenshot = [this](const nlohmann::json&, const std::atomic<bool>*) {
            add("screenshot");
            return tools::capture::Outcome{true, 0, "Screenshot saved", "shot.png"};
        };
        c.record = [this](const nlohmann::json& a, const std::atomic<bool>*) {
            add("record " + a.dump());
            if (fail) return tools::capture::Outcome{false, 0, "Could not record", "no screen"};
            on = true;
            return tools::capture::Outcome{true, 7, "Recording", "to video.mp4"};
        };
        c.stop = [this](int id) {
            add("stop " + std::to_string(id));
            if (!on.exchange(false)) return tools::capture::Outcome{false, 0, "Not recording", "nothing"};
            return tools::capture::Outcome{true, 7, "Recording saved", "video.mp4"};
        };
        c.recording = [this] { return on.load(); };
        c.open_last = [this](const std::string& kind) {
            add("open " + kind);
            return tools::capture::Outcome{true, 0, "Opened", "shot.png"};
        };
        c.set_notify = [this](tools::capture::Notify n) { notify = std::move(n); };
        c.shutdown = [this] {
            add("shutdown");
            on = false;
        };
    }
};

bool card_is(Env& e, int id, const std::string& status) {
    return e.ui.cards.count(id) && e.ui.cards[id].card.status == status;
}

}  // namespace

TEST(assistant_screen_record_then_do_stops_after_the_actions) {
    Env e("rec_then");
    FakeCapture cap;
    cap.install();
    std::string asked;
    bool was_recording = false;
    e.provider.handler = [&](const std::string&, const std::vector<agent::Message>& msgs, const std::vector<agent::ToolSpec>&,
                             const std::atomic<bool>*) {
        asked = msgs.back().content;
        was_recording = cap.on.load();
        agent::ChatResult r;
        r.ok = true;
        r.text = "Muted.";
        return r;
    };
    auto a = e.make();
    a->submit_text("Screen record then do mute the sound");
    CHECK(wait_ui(e.ui, [&] { return a->idle() && card_is(e, 1, "Done"); }));
    CHECK(asked == "mute the sound");
    CHECK(was_recording);
    CHECK(!cap.on.load());
    CHECK(cap.log().size() == 2 && cap.log()[1] == "stop 7");
    CHECK(e.ui.cards[1].card.detail == "Muted.\nvideo.mp4");
}

TEST(assistant_screen_record_stops_when_actions_fail_or_are_cancelled) {
    Env e("rec_fail");
    FakeCapture cap;
    cap.install();
    e.provider.handler = [](const std::string&, const std::vector<agent::Message>&, const std::vector<agent::ToolSpec>&,
                            const std::atomic<bool>*) {
        agent::ChatResult r;
        r.error = "server exploded";
        return r;
    };
    auto a = e.make();
    a->submit_text("screen record then open the calculator");
    CHECK(wait_ui(e.ui, [&] { return a->idle() && card_is(e, 1, "Something went wrong"); }));
    CHECK(!cap.on.load());

    e.provider.set_hold(true);
    a->submit_text("screen record then open the calculator");
    CHECK(wait_ui(e.ui, [&] { return e.provider.active_count() == 1; }));
    CHECK(cap.on.load());
    CHECK(!a->idle());
    a->submit_text("Stop.");  // cancels the actions, and with them the recording
    CHECK(wait_ui(e.ui, [&] { return a->idle() && card_is(e, 2, "Stopped"); }));
    CHECK(!cap.on.load());
    e.provider.set_hold(false);
}

TEST(assistant_recording_that_cannot_start_runs_no_actions) {
    Env e("rec_nostart");
    FakeCapture cap;
    cap.fail = true;
    cap.install();
    auto a = e.make();
    a->submit_text("screen record then lock the computer");
    CHECK(wait_ui(e.ui, [&] { return a->idle() && card_is(e, 1, "Could not record"); }));
    CHECK(e.provider.call_count() == 0);
}

TEST(assistant_recording_commands_need_no_ai_and_stop_ends_it) {
    Env e("rec_local");
    FakeCapture cap;
    cap.install();
    auto a = e.make();
    a->submit_text("screen record");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 1, "Recording"); }));
    CHECK(cap.on.load());
    a->submit_text("stop");  // nothing else is running: ends the recording
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 2, "Recording saved"); }));
    CHECK(!cap.on.load());

    a->submit_text("screen record");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 3, "Recording"); }));
    a->submit_text("stop recording");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 4, "Recording saved"); }));
    a->submit_text("take a screenshot");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 5, "Screenshot saved"); }));
    a->submit_text("open the last screenshot");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 6, "Opened"); }));
    CHECK(e.provider.call_count() == 0);

    // Ended by the Stop button: a card of its own.
    cap.notify({true, 7, "Recording saved", "button.mp4"});
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 7, "Recording saved"); }));

    a->submit_text("screen record");
    CHECK(wait_ui(e.ui, [&] { return card_is(e, 8, "Recording") && !a->idle(); }));
    a->shutdown();
    CHECK(!cap.on.load());
    CHECK(cap.log().back() == "shutdown");
}
