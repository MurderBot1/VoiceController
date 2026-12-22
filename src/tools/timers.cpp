#include "tools/timers.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "util.h"

namespace vc::tools::timers {
namespace {
namespace fs = std::filesystem;

struct State {
    std::mutex mu;         // everything below
    std::mutex notify_mu;  // held while a callback runs, so stop() can wait for it
    std::condition_variable cv;
    Store store;
    bool loaded = false;
    fs::path override_path;
    Notify notify;
    bool thread_started = false;
};

State& state() {
    static State* s = new State;  // never destroyed: the detached timer thread may outlive static destructors
    return *s;
}

fs::path path_of(const State& s) { return s.override_path.empty() ? app_dir() / "timers.json" : s.override_path; }

// False when the file is there but cannot be read: it must not be overwritten then.
bool load_locked(State& s) {
    if (s.loaded) return true;
    const fs::path p = path_of(s);
    std::error_code ec;
    std::string text;
    if (!read_text_file(p, text)) {
        if (fs::exists(p, ec)) return false;
        s.store = {};
    } else {
        auto j = nlohmann::json::parse(text, nullptr, false);
        if (!j.is_object()) {  // keep a damaged file for a human to look at
            fs::path bad = p;
            bad += ".damaged";
            fs::rename(p, bad, ec);
            log("timers: %s was damaged and has been set aside", "timers.json");
        }
        s.store = store_from_json(j);
    }
    s.loaded = true;
    return true;
}

bool save_locked(const State& s) {
    const bool ok = write_text_file(path_of(s), to_json(s.store).dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
    if (!ok) log("timers: could not save");
    return ok;
}

void loop() {
    State& s = state();
    std::unique_lock<std::mutex> lk(s.mu);
    for (;;) {
        if (!s.notify || !load_locked(s) || s.store.pending.empty()) {
            s.cv.wait_for(lk, std::chrono::seconds(30));
            continue;
        }
        const long long now = now_ms();
        long long next = s.store.pending.front().due_ms;
        for (const Entry& e : s.store.pending) next = std::min(next, e.due_ms);
        if (now < next) {
            // Short slices: the wait does not advance while the PC sleeps, and the clock can be changed.
            s.cv.wait_for(lk, std::chrono::milliseconds(std::min(next - now, 2000LL)));
            continue;
        }
        const auto alerts = collect_due(s.store, now);
        save_locked(s);
        lk.unlock();
        {
            std::lock_guard<std::mutex> nl(s.notify_mu);
            Notify notify;
            { std::lock_guard<std::mutex> g(s.mu); notify = s.notify; }
            if (notify)
                for (const Alert& a : alerts) notify(a);
        }
        lk.lock();
    }
}

Added add_locked(State& s, Entry e) {
    if (s.store.pending.size() >= kMaxPending) return {{}, "there are already " + std::to_string(kMaxPending) + " timers; cancel some first"};
    e.id = s.store.next_id++;
    s.store.pending.push_back(e);
    if (!save_locked(s)) {
        s.store.pending.pop_back();
        return {{}, "could not save the timer"};
    }
    s.cv.notify_all();
    return {e, ""};
}

constexpr const char* kUnreadable = "the saved timers cannot be read right now";

}  // namespace

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void start(Notify notify) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.notify = std::move(notify);
    if (!s.thread_started) { s.thread_started = true; std::thread(loop).detach(); }
    s.cv.notify_all();
}

void stop() {
    State& s = state();
    { std::lock_guard<std::mutex> lk(s.mu); s.notify = nullptr; }
    std::lock_guard<std::mutex> nl(s.notify_mu);  // wait out a callback that is running
}

Added add(Entry e) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!load_locked(s)) return {{}, kUnreadable};
    return add_locked(s, std::move(e));
}

Added snooze(int id, long long seconds) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!load_locked(s)) return {{}, kUnreadable};
    auto& recent = s.store.recent;
    auto it = recent.end();
    for (auto i = recent.begin(); i != recent.end(); ++i)
        if (id == 0 || i->id == id) it = i;  // the latest match
    if (it == recent.end()) return {{}, id ? "that timer has not gone off" : "nothing has gone off to snooze"};
    Entry e;
    e.message = it->message;
    e.due_ms = now_ms() + seconds * 1000;
    e.at_minute = minute_of_day(e.due_ms / 1000);
    Added added = add_locked(s, e);
    if (added.entry.id) {
        recent.erase(it);  // so a second "snooze" takes the one before
        save_locked(s);
    }
    return added;
}

bool cancel(int id) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!load_locked(s)) return false;
    auto& v = s.store.pending;
    auto it = std::find_if(v.begin(), v.end(), [&](const Entry& e) { return e.id == id; });
    if (it == v.end()) return false;
    v.erase(it);
    save_locked(s);
    s.cv.notify_all();
    return true;
}

std::vector<Entry> list() {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!load_locked(s)) return {};
    auto out = s.store.pending;
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.due_ms < b.due_ms; });
    return out;
}

void set_storage_path_for_tests(const fs::path& p) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.override_path = p;
    s.store = {};
    s.loaded = false;
}

}  // namespace vc::tools::timers
