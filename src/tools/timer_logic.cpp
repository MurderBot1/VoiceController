#include "tools/timer_logic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <utility>

#include "util.h"

namespace vc::tools::timers {
namespace {
using nlohmann::json;

std::tm local_tm(long long t_s) {
    std::time_t t = (std::time_t)t_s;
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

// `base`'s date plus `add_days`, at `minute` local time. mktime normalises month/year overflow and applies DST.
long long at_local(std::tm base, int add_days, int minute) {
    base.tm_mday += add_days;
    base.tm_hour = minute / 60;
    base.tm_min = minute % 60;
    base.tm_sec = 0;
    base.tm_isdst = -1;
    return (long long)std::mktime(&base);
}

bool weekend(long long t_s) {
    int d = local_tm(t_s).tm_wday;
    return d == 0 || d == 6;
}

std::string clock_text(const std::tm& tm) {
    char b[8] = {};
    std::strftime(b, sizeof(b), "%H:%M", &tm);
    return b;
}

int weekday_index(const std::string& d) {
    static const char* names[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
    for (int i = 0; i < 7; ++i)
        if (d == names[i] || d == std::string(names[i]).substr(0, 3)) return i;
    return -1;
}

std::string describe(const Entry& e) { return e.message.empty() ? "Timer #" + std::to_string(e.id) : e.message; }

}  // namespace

const char* repeat_name(Repeat r) {
    static const char* names[] = {"none", "hourly", "daily", "weekdays", "weekly", "interval"};
    return names[(int)r];
}

bool parse_repeat(const std::string& s, Repeat& out) {
    std::string v = to_lower(trim(s));
    if (v.empty()) { out = Repeat::None; return true; }
    for (int i = 0; i <= (int)Repeat::Interval; ++i)
        if (v == repeat_name((Repeat)i)) { out = (Repeat)i; return true; }
    return false;
}

bool parse_clock(const std::string& s, int& out) {
    std::string v;
    for (char c : to_lower(s))
        if (c != ' ' && c != '\t') v += c;
    if (v == "noon" || v == "midday") { out = 12 * 60; return true; }
    if (v == "midnight") { out = 0; return true; }
    int half = 0;  // 1 = am, 2 = pm
    for (auto [suffix, which] : {std::pair<const char*, int>{"a.m.", 1}, {"p.m.", 2}, {"am", 1}, {"pm", 2}}) {
        std::string x = suffix;
        if (v.size() > x.size() && v.compare(v.size() - x.size(), x.size(), x) == 0) {
            v.resize(v.size() - x.size());
            half = which;
            break;
        }
    }
    size_t sep = v.find_first_of(":.h");
    std::string hh = v.substr(0, sep), mm = sep == std::string::npos ? "" : v.substr(sep + 1);
    auto digits = [](const std::string& d) {
        return !d.empty() && d.size() <= 2 && std::all_of(d.begin(), d.end(), [](unsigned char c) { return std::isdigit(c); });
    };
    if (!digits(hh) || (sep != std::string::npos && (mm.size() != 2 || !digits(mm)))) return false;
    int h = std::stoi(hh), m = mm.empty() ? 0 : std::stoi(mm);
    if (m > 59) return false;
    if (half) {
        if (h < 1 || h > 12) return false;
        h = h % 12 + (half == 2 ? 12 : 0);
    } else if (h > 23 || (sep == std::string::npos && h >= 1 && h <= 12)) {
        return false;
    }
    out = h * 60 + m;
    return true;
}

bool resolve_time(const std::string& time, const std::string& day, long long now_s, long long& due_s, std::string& error) {
    int minute = 0;
    if (!parse_clock(time, minute)) {
        error = "give the time as 24-hour HH:MM, or with am/pm (\"5pm\")";
        return false;
    }
    const std::tm now = local_tm(now_s);
    std::string d = to_lower(trim(day));
    const bool next = d.rfind("next ", 0) == 0;
    if (next) d = trim(d.substr(5));

    if (d.empty()) {
        due_s = at_local(now, 0, minute);
        if (due_s <= now_s) due_s = at_local(now, 1, minute);
    } else if (d == "today") {
        due_s = at_local(now, 0, minute);
    } else if (d == "tomorrow") {
        due_s = at_local(now, 1, minute);
    } else if (int wd = weekday_index(d); wd >= 0) {
        int ahead = (wd - now.tm_wday + 7) % 7;
        if (ahead == 0 && (next || at_local(now, 0, minute) <= now_s)) ahead = 7;
        due_s = at_local(now, ahead, minute);
    } else {
        bool shape = d.size() == 10 && d[4] == '-' && d[7] == '-';
        for (size_t i = 0; shape && i < d.size(); ++i)
            if (i != 4 && i != 7) shape = std::isdigit((unsigned char)d[i]) != 0;
        if (!shape) {
            error = "give the day as today, tomorrow, a weekday name or YYYY-MM-DD";
            return false;
        }
        std::tm date{};
        date.tm_year = std::stoi(d.substr(0, 4)) - 1900;
        date.tm_mon = std::stoi(d.substr(5, 2)) - 1;
        date.tm_mday = std::stoi(d.substr(8, 2));
        if (date.tm_year < 100 || date.tm_year > 200) { error = "that date is out of range"; return false; }
        due_s = at_local(date, 0, minute);
        const std::tm got = local_tm(due_s);
        if (got.tm_mon != date.tm_mon || got.tm_mday != date.tm_mday) { error = "there is no such date"; return false; }
    }
    if (due_s <= now_s) { error = "that time has already passed (" + format_when(due_s, now_s) + ")"; return false; }
    if (due_s - now_s > kMaxAheadSeconds) { error = "that is more than a year away"; return false; }
    return true;
}

int minute_of_day(long long t_s) {
    const std::tm tm = local_tm(t_s);
    return tm.tm_hour * 60 + tm.tm_min;
}

std::string format_when(long long t_s, long long now_s) {
    const std::tm tm = local_tm(t_s), now = local_tm(now_s);
    for (auto [days, word] : {std::pair<int, const char*>{0, "today"}, {1, "tomorrow"}, {-1, "yesterday"}}) {
        const std::tm other = local_tm(at_local(now, days, 12 * 60));
        if (tm.tm_year == other.tm_year && tm.tm_yday == other.tm_yday) return std::string(word) + " at " + clock_text(tm);
    }
    char head[32] = {}, month[8] = {};
    std::strftime(head, sizeof(head), "%a", &tm);
    std::strftime(month, sizeof(month), "%b", &tm);
    std::string out = std::string(head) + " " + std::to_string(tm.tm_mday) + " " + month;
    if (tm.tm_year != now.tm_year) out += " " + std::to_string(tm.tm_year + 1900);
    return out + " at " + clock_text(tm);
}

void settle_first(Entry& e) {
    if (e.repeat != Repeat::Weekdays) return;
    const std::tm first = local_tm(e.due_ms / 1000);
    for (int i = 1; i <= 2 && weekend(e.due_ms / 1000); ++i) e.due_ms = at_local(first, i, e.at_minute) * 1000;
}

long long next_due_ms(const Entry& e, long long now_ms) {
    if (e.repeat == Repeat::Hourly || e.repeat == Repeat::Interval) {
        const long long step = (e.repeat == Repeat::Hourly ? 3600 : std::max(e.every_s, 60LL)) * 1000;
        if (e.due_ms > now_ms) return e.due_ms;
        return e.due_ms + ((now_ms - e.due_ms) / step + 1) * step;
    }
    const std::tm first = local_tm(e.due_ms / 1000);
    const int step = e.repeat == Repeat::Weekly ? 7 : 1;
    // Skip close to now first, so that a very old entry does not take thousands of rounds.
    long long days = std::max(0LL, (now_ms - e.due_ms) / 86400000 - 2);
    days -= days % step;
    for (long long n = days + step;; n += step) {
        const long long t = at_local(first, (int)n, e.at_minute);
        if (t * 1000 > now_ms && !(e.repeat == Repeat::Weekdays && weekend(t))) return t * 1000;
    }
}

std::vector<Alert> collect_due(Store& s, long long now_ms) {
    std::vector<Entry> due;
    for (size_t i = 0; i < s.pending.size();) {
        Entry& e = s.pending[i];
        if (e.due_ms > now_ms) { ++i; continue; }
        due.push_back(e);
        if (e.repeat == Repeat::None) {
            s.pending.erase(s.pending.begin() + (long)i);
        } else {
            e.due_ms = next_due_ms(e, now_ms);
            ++i;
        }
    }
    std::sort(due.begin(), due.end(), [](const Entry& a, const Entry& b) { return a.due_ms < b.due_ms; });

    std::vector<Alert> out;
    std::string missed;
    int missed_count = 0;
    for (const Entry& e : due) {
        s.recent.erase(std::remove_if(s.recent.begin(), s.recent.end(), [&](const Entry& r) { return r.id == e.id; }), s.recent.end());
        s.recent.push_back(e);
        if (now_ms - e.due_ms > kMissedAfterMs) {
            ++missed_count;
            missed += (missed.empty() ? "" : "\n") + describe(e) + " - was due " + format_when(e.due_ms / 1000, now_ms / 1000);
        } else if (e.message.empty()) {
            out.push_back({"Timer finished", "Your timer is up."});
        } else {
            out.push_back({"Reminder", e.message});
        }
    }
    if (s.recent.size() > kMaxRecent) s.recent.erase(s.recent.begin(), s.recent.end() - (long)kMaxRecent);
    if (missed_count)
        out.insert(out.begin(), {missed_count == 1 ? "Missed reminder" : std::to_string(missed_count) + " missed reminders", missed});
    return out;
}

json to_json(const Store& s) {
    auto list = [](const std::vector<Entry>& v) {
        json a = json::array();
        for (const Entry& e : v)
            a.push_back({{"id", e.id}, {"due_ms", e.due_ms}, {"message", e.message}, {"repeat", repeat_name(e.repeat)},
                         {"every_s", e.every_s}, {"at_minute", e.at_minute}});
        return a;
    };
    return {{"version", 1}, {"next_id", s.next_id}, {"pending", list(s.pending)}, {"recent", list(s.recent)}};
}

Store store_from_json(const json& j) {
    Store s;
    if (!j.is_object()) return s;
    auto num = [](const json& o, const char* k) {
        return o.contains(k) && o[k].is_number_integer() ? o[k].get<long long>() : 0LL;
    };
    auto text = [](const json& o, const char* k) {
        return o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string();
    };
    auto list = [&](const char* key, std::vector<Entry>& out, size_t cap) {
        if (!j.contains(key) || !j[key].is_array()) return;
        for (const json& o : j[key]) {
            if (!o.is_object() || out.size() >= cap) continue;
            Entry e;
            e.id = (int)num(o, "id");
            e.due_ms = num(o, "due_ms");
            e.message = text(o, "message");
            e.every_s = num(o, "every_s");
            e.at_minute = (int)num(o, "at_minute");
            // Year 3000 is far beyond anything set here, and keeps the arithmetic and mktime in range.
            if (e.id <= 0 || e.due_ms <= 0 || e.due_ms > 32503680000000LL || e.at_minute < 0 || e.at_minute >= 24 * 60 ||
                !parse_repeat(text(o, "repeat"), e.repeat))
                continue;
            s.next_id = std::max(s.next_id, e.id + 1);
            out.push_back(std::move(e));
        }
    };
    s.next_id = std::max(1, (int)num(j, "next_id"));
    list("pending", s.pending, kMaxPending);
    list("recent", s.recent, kMaxRecent);
    return s;
}

std::vector<float> chime(int rate) {
    std::vector<float> out;
    for (int beep = 0; beep < 3; ++beep) {
        const int n = rate * 16 / 100, fade = std::max(1, rate / 100);
        for (int i = 0; i < n; ++i) {
            const float env = std::min({1.f, i / (float)fade, (n - i) / (float)fade});
            out.push_back(0.3f * env * (float)std::sin(6.283185307 * 880.0 * i / rate));
        }
        out.insert(out.end(), (size_t)(rate * 9 / 100), 0.f);
    }
    return out;
}

}  // namespace vc::tools::timers
