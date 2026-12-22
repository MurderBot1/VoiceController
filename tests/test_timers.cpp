// Timers and reminders. Everything is stored in a scratch file, never the user's own timers.json.
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "test.h"
#include "tools/timers.h"
#include "util.h"

using namespace vc;
namespace tm_ = vc::tools::timers;
namespace fs = std::filesystem;

namespace {

long long local(int year, int month, int day, int hour, int minute) {
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_isdst = -1;
    return (long long)std::mktime(&t);
}

const long long kNow = local(2027, 1, 13, 10, 0);  // a Wednesday

long long resolve(const char* time, const char* day) {
    long long due = 0;
    std::string error;
    return tm_::resolve_time(time, day, kNow, due, error) ? due : -1;
}

tm_::Entry entry(int id, long long due_s, const char* message, tm_::Repeat repeat = tm_::Repeat::None) {
    tm_::Entry e;
    e.id = id;
    e.due_ms = due_s * 1000;
    e.message = message;
    e.repeat = repeat;
    e.at_minute = tm_::minute_of_day(due_s);
    return e;
}

struct TempStore {
    fs::path path;
    TempStore() {
        path = fs::temp_directory_path() /
               ("vc_test_timers_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        tm_::set_storage_path_for_tests(path);
    }
    ~TempStore() {
        tm_::stop();
        std::error_code ec;
        fs::remove(path, ec);
        path += ".damaged";
        fs::remove(path, ec);
        tm_::set_storage_path_for_tests(path.parent_path() / "vc_test_timers_unused.json");
    }
};

}  // namespace

TEST(timer_clock_times) {
    int m = -1;
    CHECK(tm_::parse_clock("17:00", m) && m == 17 * 60);
    CHECK(tm_::parse_clock("5pm", m) && m == 17 * 60);
    CHECK(tm_::parse_clock("5:30 p.m.", m) && m == 17 * 60 + 30);
    CHECK(tm_::parse_clock("12am", m) && m == 0);
    CHECK(tm_::parse_clock("12 PM", m) && m == 12 * 60);
    CHECK(tm_::parse_clock("noon", m) && m == 12 * 60);
    CHECK(tm_::parse_clock("05:00", m) && m == 5 * 60);
    CHECK(tm_::parse_clock("17", m) && m == 17 * 60);
    for (const char* bad : {"5", "25:00", "17:60", "13pm", "0am", "soon", "", "5:3", "123:00"}) CHECK(!tm_::parse_clock(bad, m));
}

TEST(timer_days_and_dates) {
    CHECK(resolve("5pm", "") == local(2027, 1, 13, 17, 0));
    CHECK(resolve("9am", "") == local(2027, 1, 14, 9, 0));  // already past today
    CHECK(resolve("5pm", "tomorrow") == local(2027, 1, 14, 17, 0));
    CHECK(resolve("9am", "today") == -1);
    CHECK(resolve("9am", "Friday") == local(2027, 1, 15, 9, 0));
    CHECK(resolve("5pm", "wednesday") == local(2027, 1, 13, 17, 0));
    CHECK(resolve("5pm", "next wed") == local(2027, 1, 20, 17, 0));
    CHECK(resolve("9am", "wednesday") == local(2027, 1, 20, 9, 0));
    CHECK(resolve("08:15", "2027-03-02") == local(2027, 3, 2, 8, 15));
    CHECK(resolve("08:15", "2027-02-30") == -1);
    CHECK(resolve("08:15", "2026-03-02") == -1);
    CHECK(resolve("08:15", "2030-03-02") == -1);
    CHECK(resolve("08:15", "someday") == -1);
    CHECK(tm_::format_when(local(2027, 1, 13, 17, 0), kNow) == "today at 17:00");
    CHECK(tm_::format_when(local(2027, 1, 14, 9, 5), kNow) == "tomorrow at 09:05");
    CHECK(tm_::format_when(local(2027, 1, 19, 9, 0), kNow) == "Tue 19 Jan at 09:00");
}

TEST(timer_repeats) {
    const long long friday = local(2027, 1, 15, 9, 0);
    CHECK(tm_::next_due_ms(entry(1, friday, "", tm_::Repeat::Daily), friday * 1000) == local(2027, 1, 16, 9, 0) * 1000);
    CHECK(tm_::next_due_ms(entry(1, friday, "", tm_::Repeat::Weekdays), friday * 1000) == local(2027, 1, 18, 9, 0) * 1000);
    CHECK(tm_::next_due_ms(entry(1, friday, "", tm_::Repeat::Weekly), friday * 1000) == local(2027, 1, 22, 9, 0) * 1000);
    CHECK(tm_::next_due_ms(entry(1, friday, "", tm_::Repeat::Hourly), (friday + 7300) * 1000) == (friday + 3 * 3600) * 1000);
    // Months later, still on the same weekday and time of day.
    CHECK(tm_::next_due_ms(entry(1, friday, "", tm_::Repeat::Weekly), local(2027, 6, 1, 0, 0) * 1000) == local(2027, 6, 4, 9, 0) * 1000);

    tm_::Entry saturday = entry(1, local(2027, 1, 16, 9, 0), "", tm_::Repeat::Weekdays);
    tm_::settle_first(saturday);
    CHECK(saturday.due_ms == local(2027, 1, 18, 9, 0) * 1000);
}

TEST(timer_due_and_missed) {
    const long long now = kNow * 1000;
    tm_::Store s;
    s.pending = {entry(1, kNow - 3600, "stretch"), entry(2, kNow - 7200, "standup", tm_::Repeat::Daily),
                 entry(3, kNow - 1, "tea"), entry(4, kNow - 1, ""), entry(5, kNow + 60, "later")};
    auto alerts = tm_::collect_due(s, now);
    CHECK(alerts.size() == 3);
    if (alerts.size() != 3) return;
    CHECK(alerts[0].title == "2 missed reminders");
    CHECK(alerts[0].text == "standup - was due today at 08:00\nstretch - was due today at 09:00");
    CHECK(alerts[1].title == "Reminder" && alerts[1].text == "tea");
    CHECK(alerts[2].title == "Timer finished");
    CHECK(s.pending.size() == 2 && s.pending[0].id == 2 && s.pending[0].due_ms == local(2027, 1, 14, 8, 0) * 1000);
    CHECK(s.recent.size() == 4);
    CHECK(tm_::collect_due(s, now).empty());
}

TEST(timer_json_skips_nonsense) {
    auto j = nlohmann::json::parse(
        R"({"next_id":2,"pending":[{"id":7,"due_ms":1000,"repeat":"daily"},{"id":0,"due_ms":1},{"id":8,"due_ms":"x"},5,
            {"id":9,"due_ms":99999999999999999},{"id":10,"due_ms":1,"repeat":"never"}],"recent":"no"})");
    tm_::Store s = tm_::store_from_json(j);
    CHECK(s.pending.size() == 1 && s.pending[0].id == 7 && s.pending[0].repeat == tm_::Repeat::Daily);
    CHECK(s.next_id == 8 && s.recent.empty());
    CHECK(tm_::to_json(tm_::store_from_json(tm_::to_json(s))) == tm_::to_json(s));
    CHECK(!tm_::chime(16000).empty());
}

TEST(timers_persist_fire_snooze_and_cancel) {
    TempStore t;
    std::mutex mu;
    std::vector<tm_::Alert> got;
    auto count = [&] { std::lock_guard<std::mutex> lk(mu); return got.size(); };
    auto wait_for = [&](size_t n) {
        for (int i = 0; i < 300 && count() < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return count() >= n;
    };

    tm_::Entry later, soon, overdue;
    later.due_ms = tm_::now_ms() + 3600 * 1000;
    later.message = "later";
    overdue.due_ms = tm_::now_ms() - 3600 * 1000;
    overdue.message = "while closed";
    const int keep = tm_::add(later).entry.id;
    CHECK(keep > 0 && tm_::add(overdue).entry.id > keep);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(count() == 0);  // nothing goes off before start()

    tm_::set_storage_path_for_tests(t.path);  // as after a restart: forget memory, read the file
    CHECK(tm_::list().size() == 2);
    tm_::start([&](const tm_::Alert& a) { std::lock_guard<std::mutex> lk(mu); got.push_back(a); });
    CHECK(wait_for(1));
    CHECK(got[0].title == "Missed reminder" && got[0].text.find("while closed") == 0);

    soon.due_ms = tm_::now_ms() + 50;
    soon.message = "unit reminder";
    tm_::add(soon);
    CHECK(wait_for(2));
    CHECK(got[1].title == "Reminder" && got[1].text == "unit reminder");
    CHECK(tm_::list().size() == 1);

    auto snoozed = tm_::snooze(0, 600);
    CHECK(snoozed.entry.id > 0 && snoozed.entry.message == "unit reminder");
    CHECK(tm_::snooze(0, 600).entry.message == "while closed");  // the one before
    CHECK(tm_::snooze(0, 600).entry.id == 0);
    CHECK(tm_::cancel(keep));
    CHECK(!tm_::cancel(keep));

    tm_::stop();
    tm_::Entry after_stop;
    after_stop.due_ms = tm_::now_ms();
    tm_::add(after_stop);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(count() == 2);
    tm_::set_storage_path_for_tests(t.path);
    CHECK(tm_::list().size() == 3);  // two snoozes and the one added after stop()
}

TEST(timers_keep_a_damaged_file_aside) {
    TempStore t;
    write_text_file(t.path, "{ not json");
    CHECK(tm_::list().empty());
    fs::path bad = t.path;
    bad += ".damaged";
    CHECK(fs::exists(bad));
}
