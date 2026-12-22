#include "tools/timers.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "util.h"

namespace vc::tools::timers {
namespace {

using Clock = std::chrono::steady_clock;

struct Entry {
    Clock::time_point due;
    std::string message;
};

struct State {
    std::mutex mu;
    std::condition_variable cv;
    std::map<int, Entry> entries;
    std::function<void(const std::string&, const std::string&)> notify;
    int next_id = 1;
    bool started = false;
};

State& state() {
    static State* s = new State;  // never destroyed: the detached timer thread may outlive static destructors
    return *s;
}

void default_notify(const std::string& title, const std::string& text) {
    std::thread([t = widen(title), m = widen(text)] {
        MessageBoxW(nullptr, m.c_str(), t.c_str(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
    }).detach();
}

void loop() {
    State& s = state();
    std::unique_lock<std::mutex> lk(s.mu);
    for (;;) {
        if (s.entries.empty()) { s.cv.wait(lk); continue; }
        auto next = std::min_element(s.entries.begin(), s.entries.end(),
                                     [](const auto& a, const auto& b) { return a.second.due < b.second.due; });
        if (Clock::now() < next->second.due) {
            const auto due = next->second.due;  // copy: the entry may be cancelled while we wait
            s.cv.wait_until(lk, due);
            continue;
        }
        std::string message = next->second.message;
        s.entries.erase(next);
        auto notify = s.notify;
        lk.unlock();
        MessageBeep(MB_ICONASTERISK);
        const std::string title = message.empty() ? "Timer finished" : "Reminder";
        const std::string text = message.empty() ? "Your timer is up." : message;
        if (notify) notify(title, text);
        else default_notify(title, text);
        lk.lock();
    }
}

}  // namespace

void set_notifier(std::function<void(const std::string&, const std::string&)> notify) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.notify = std::move(notify);
}

int add(long long milliseconds, const std::string& message) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.started) { s.started = true; std::thread(loop).detach(); }
    int id = s.next_id++;
    s.entries[id] = {Clock::now() + std::chrono::milliseconds(milliseconds), message};
    s.cv.notify_all();
    return id;
}

bool cancel(int id) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    bool erased = s.entries.erase(id) > 0;
    s.cv.notify_all();
    return erased;
}

std::vector<Info> list() {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<Info> out;
    for (const auto& [id, e] : s.entries)
        out.push_back({id, std::chrono::duration_cast<std::chrono::seconds>(e.due - Clock::now() + std::chrono::milliseconds(999)).count(), e.message});
    return out;
}

}  // namespace vc::tools::timers
