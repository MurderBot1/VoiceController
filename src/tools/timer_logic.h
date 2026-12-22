#pragma once
// The portable, side-effect free half of timers and reminders: clock/date parsing, repeats, what is due, and the JSON
// form. tools/timers.{h,cpp} add the thread and the file.
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace vc::tools::timers {

enum class Repeat { None, Hourly, Daily, Weekdays, Weekly, Interval };

struct Entry {
    int id = 0;
    long long due_ms = 0;  // Unix time
    std::string message;   // "" = a plain timer
    Repeat repeat = Repeat::None;
    long long every_s = 0;  // Repeat::Interval
    int at_minute = 0;      // local time of day that Daily/Weekdays/Weekly keep (stays right across DST changes)
};

struct Store {
    int next_id = 1;
    std::vector<Entry> pending;
    std::vector<Entry> recent;  // gone off lately, newest last: what "snooze" applies to
};

struct Alert {
    std::string title, text;
};

constexpr size_t kMaxPending = 100;
constexpr size_t kMaxRecent = 10;
constexpr long long kMaxAheadSeconds = 366LL * 86400;
constexpr long long kMissedAfterMs = 60 * 1000;  // later than this counts as missed (app closed, PC asleep)

const char* repeat_name(Repeat r);  // "none", "hourly", ...
bool parse_repeat(const std::string& s, Repeat& out);

// "17:00", "5pm", "5:30 a.m.", "noon", "midnight" -> minutes after midnight. A bare 1-12 is ambiguous and refused.
bool parse_clock(const std::string& s, int& minute_of_day);

// Local time `time` on `day` ("" = the next time it comes round, "today", "tomorrow", a weekday, "YYYY-MM-DD").
// Returns false with `error` set for unreadable or past times.
bool resolve_time(const std::string& time, const std::string& day, long long now_s, long long& due_s, std::string& error);

int minute_of_day(long long t_s);                     // local
std::string format_when(long long t_s, long long now_s);  // "today at 17:00", "tomorrow at 09:00", "Tue 5 Jan at 09:00"

// Moves a new weekday reminder that falls on a weekend to Monday.
void settle_first(Entry& e);
// The first occurrence of a repeating entry after `now_ms`.
long long next_due_ms(const Entry& e, long long now_ms);

// Takes every due entry out of `s` (re-arming repeating ones) and returns what to announce. Everything that is overdue
// by more than kMissedAfterMs is reported together in one alert.
std::vector<Alert> collect_due(Store& s, long long now_ms);

nlohmann::json to_json(const Store& s);
Store store_from_json(const nlohmann::json& j);  // skips entries that do not make sense

std::vector<float> chime(int sample_rate);  // the alert sound: three short beeps

}  // namespace vc::tools::timers
