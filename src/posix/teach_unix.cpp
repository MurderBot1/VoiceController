// "Watch what I do" on macOS/Linux: the counterpart of src/tools/teach_win.cpp, with the same privacy rules:
//  - input is observed only between an explicit start and stop (at most teach::kMaxSeconds), with an indicator on screen;
//  - characters are never read from the keyboard: typed text is what appeared in the focused field, and password fields
//    are never read at all;
//  - nothing is logged or sent to the model; the steps are shown locally and saved only if the user presses Save.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

#include "agent/routines.h"
#include "agent/teach.h"
#include "posix/desktop.h"
#include "posix/teach_unix.h"
#include "tools/app_logic.h"
#include "tools/builtin.h"
#include "tools/invoke.h"
#include "util.h"

namespace vc::teach::unix_rec {
namespace {
using tools::json;

std::mutex g_ui_mu;
Ui g_ui;
Ui ui() {
    std::lock_guard<std::mutex> lk(g_ui_mu);
    return g_ui;
}

struct Recording {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<desk::InputEvent> queue;
    bool stop = false, discard = false;
};

// Fills the window fields and whether the control may be looked at at all.
Target describe(const desk::Window& w) {
    Target t;
    t.blocked = !w.id || w.own || w.protected_;
    if (t.blocked) return t;
    t.app = w.process;
    t.window = w.title;
    t.window_class = w.window_class;
    t.popup = w.popup;
    return t;
}

// The focused control and, for a readable field, its text.
bool focused(Target* t, std::string* value) {
    desk::Window w;
    if (!desk::desktop().front(&w)) w = {};
    *t = describe(w);
    if (t->blocked) return true;
    desk::Element e;
    if (!desk::desktop().focused(&e)) return false;
    t->role = e.role;
    t->name = clip_name(trim(e.name));
    t->password = e.password;
    value->clear();
    // Terminal contents and password fields are never read.
    if (!t->password && !tools::app::is_terminal_process(t->app)) *value = desk::desktop().value(e);
    if (value->size() > 4000) value->clear();
    return true;
}

bool target_at(int x, int y, Target* t) {
    desk::Window w;
    desk::Element e;
    if (!desk::desktop().element_at(x, y, &e, &w)) return false;
    *t = describe(w);
    if (t->blocked) return true;
    if (e.password) {
        t->password = true;
        return true;
    }
    if (e.role != "element") {
        t->role = e.role;
        t->name = clip_name(trim(e.name));
    }
    return true;
}

void record(Recording& rec, Session& session) {
    int last_x = 0, last_y = 0;
    std::uint64_t last_time = 0;
    bool last_right = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kMaxSeconds);
    for (;;) {
        desk::InputEvent ev{};
        bool have = false;
        {
            std::unique_lock<std::mutex> lk(rec.mu);
            rec.cv.wait_for(lk, std::chrono::milliseconds(150), [&] { return rec.stop || !rec.queue.empty(); });
            if (rec.discard) return;
            if (!rec.queue.empty()) {
                ev = std::move(rec.queue.front());
                rec.queue.pop_front();
                have = true;
            } else if (rec.stop) {
                break;
            }
        }
        if (session.full() || std::chrono::steady_clock::now() >= deadline) break;
        Target t;
        std::string value;
        if (!have) {  // idle: remember what the focused field holds before anything is typed into it
            if (focused(&t, &value)) session.focus(t, value);
            continue;
        }
        if (ev.kind == desk::InputEvent::Click) {
            bool twice = !ev.right && !last_right && ev.time_ms - last_time <= 500 && std::abs(ev.x - last_x) <= 4 &&
                         std::abs(ev.y - last_y) <= 4;
            last_x = ev.x;
            last_y = ev.y;
            last_time = twice ? 0 : ev.time_ms;
            last_right = ev.right;
            if (target_at(ev.x, ev.y, &t)) session.click(t, ev.right ? Click::Right : twice ? Click::Double : Click::Left);
        } else if (ev.kind == desk::InputEvent::Tab) {
            session.flush();
        } else {
            if (ev.kind == desk::InputEvent::TypingUp)
                std::this_thread::sleep_for(std::chrono::milliseconds(40));  // let the field take the key
            if (!focused(&t, &value)) continue;
            if (ev.kind == desk::InputEvent::TypingDown) session.focus(t, value);
            else if (ev.kind == desk::InputEvent::TypingUp) session.typing(t, value);
            else if (ev.kind == desk::InputEvent::Enter) session.enter(t);
            else {
#ifdef __APPLE__
                session.shortcut(t, session_keys(ev.keys, t.role, true));
#else
                session.shortcut(t, ev.keys);
#endif
            }
        }
    }
    session.flush();
}

SaveResult save(const Session& s, const tools::Registry& reg, const std::string& name, bool replace) {
    json steps = json::array();
    for (auto& step : s.steps()) steps.push_back({{"tool", step.tool}, {"args", step.args}});
    routines::Routine r, old;
    SaveResult out;
    if (!routines::parse({{"name", name}, {"steps", steps}}, reg, r, &out.error)) return out;
    if (!replace && routines::find(r.name, old)) {
        out.exists = true;
        return out;
    }
    out.saved = routines::upsert(r, &out.error);
    return out;
}

struct Recorder {
    std::mutex mu;
    std::thread thread;
    std::shared_ptr<Recording> rec;
    std::shared_ptr<std::atomic<bool>> busy = std::make_shared<std::atomic<bool>>(false);  // recording or reviewing
    std::atomic<bool> recording{false};
    ~Recorder() { stop_thread(); }
    void stop_thread() {
        std::lock_guard<std::mutex> lk(mu);
        if (rec) {
            std::lock_guard<std::mutex> rk(rec->mu);
            rec->discard = rec->stop = true;
            rec->cv.notify_all();
        }
        if (thread.joinable()) thread.join();
    }
};

Recorder& recorder() {
    static Recorder r;
    return r;
}

void run(Recorder& owner, std::shared_ptr<Recording> rec, std::string name, const tools::Registry* reg,
         std::promise<std::string> ready) {
    Ui front = ui();
    auto busy = owner.busy;
    std::string err;
    std::function<void()> unobserve;
    if (!front.show_indicator || !front.review) err = "watching needs the VoiceController window (not available here).";
    else if (desk::desktop().accessibility(&err))
        unobserve = desk::observe_input(
            [rec](const desk::InputEvent& e) {
                std::lock_guard<std::mutex> lk(rec->mu);
                if (rec->queue.size() < 500) rec->queue.push_back(e);
                rec->cv.notify_all();
            },
            &err);
    if (!unobserve) {
        *busy = false;
        ready.set_value(err.empty() ? std::string("could not start watching.") : err);
        return;
    }
    front.show_indicator(kMaxSeconds, [rec](bool discard) {
        std::lock_guard<std::mutex> lk(rec->mu);
        rec->discard = rec->discard || discard;
        rec->stop = true;
        rec->cv.notify_all();
    });
    owner.recording = true;
    ready.set_value({});

    auto session = std::make_shared<Session>();
    record(*rec, *session);

    unobserve();
    owner.recording = false;
    if (front.hide_indicator) front.hide_indicator();
    bool discard;
    {
        std::lock_guard<std::mutex> lk(rec->mu);
        discard = rec->discard;
    }
    if (discard) {
        *busy = false;
        return;
    }
    front.review(
        review_text(*session), name, !session->steps().empty(),
        [session, reg](const std::string& n, bool replace) { return save(*session, *reg, n, replace); },
        [busy] { *busy = false; });
}

std::string start(const std::string& name, const tools::Registry* reg) {
    Recorder& owner = recorder();
    std::lock_guard<std::mutex> lk(owner.mu);
    if (*owner.busy) return "Error: already watching, or a review window is still open.";
    if (owner.thread.joinable()) owner.thread.join();
    *owner.busy = true;
    owner.rec = std::make_shared<Recording>();
    std::promise<std::string> ready;
    auto result = ready.get_future();
    owner.thread = std::thread(run, std::ref(owner), owner.rec, name, reg, std::move(ready));
    std::string err = result.get();
    if (!err.empty()) return "Error: " + err;
    return "Watching. Tell the user to do the task now, then say 'stop watching' or press Done. It stops by itself after " +
           std::to_string(kMaxSeconds / 60) + " minutes.";
}

std::string stop(bool discard) {
    Recorder& owner = recorder();
    std::lock_guard<std::mutex> lk(owner.mu);
    if (!owner.recording || !owner.rec) return "Error: not watching at the moment.";
    {
        std::lock_guard<std::mutex> rk(owner.rec->mu);
        owner.rec->discard = owner.rec->discard || discard;
        owner.rec->stop = true;
        owner.rec->cv.notify_all();
    }
    if (discard) return "Stopped and discarded.";
    return "Stopped. The recorded steps are in a window on screen, where the user names and saves them (or discards them). "
           "You are not given their contents.";
}

}  // namespace

void set_ui(Ui new_ui) {
    std::lock_guard<std::mutex> lk(g_ui_mu);
    g_ui = std::move(new_ui);
}

void shutdown() {
    recorder().stop_thread();
    Ui front = ui();
    if (front.close_review) front.close_review();
}

std::string session_keys(const std::string& keys, const std::string& focused_role, bool mac) {
    if (!mac || keys.rfind("cmd+", 0) != 0) return keys;
    std::string k = keys.substr(4);
    bool text = focused_role == "textbox" || focused_role == "document" || focused_role == "dropdown";
    bool editing = text && (k == "a" || k == "c" || k == "x" || k == "z" || k == "backspace" || k == "delete");
    return k == "v" || editing ? "ctrl+" + k : keys;
}

}  // namespace vc::teach::unix_rec

namespace vc::tools {
void register_desktop_teach_tools(Registry& r) {
    const Registry* reg = &r;
    Tool start{"start_watching",
               "Teach by doing: when the user says 'watch what I do' (or wants to show you a task), record their clicks and typing "
               "as a routine they can replay later with run_routine. Records nothing until called.",
               schema_object({{"name", prop_string("Optional: what the user wants to call the routine")}}), Tier::Confirm,
               [reg](const json& a) {
                   return teach::unix_rec::start(a.contains("name") && a["name"].is_string() ? a["name"].get<std::string>() : "",
                                                 reg);
               },
               [](const json&) { return std::string("Record your clicks and typing until you stop it"); }};
    // The user asking for it in their own words is the approval.
    start.auto_approve = [](const json&) {
        const CallContext* c = current_call();
        if (!c) return false;
        for (const char* w : {"watch", "record", "teach", "learn", "show you"})
            if (app::has_word(c->request, w)) return true;
        return false;
    };
    r.add(std::move(start));

    r.add({"stop_watching",
           "Stop recording what the user does (after start_watching). The steps are then shown to the user to save or discard.",
           schema_object({{"discard", prop_enum("Throw the recording away (default false)", {"true", "false"})}}), Tier::Safe,
           [](const json& a) {
               bool discard = a.contains("discard") && (a["discard"] == json(true) || a["discard"] == json("true"));
               return teach::unix_rec::stop(discard);
           },
           nullptr});
}
}  // namespace vc::tools
