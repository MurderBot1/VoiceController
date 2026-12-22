#include "tools/capture_command.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <set>
#include <sstream>
#include <vector>

namespace vc::tools::capture {
namespace {

struct Word {
    std::string w;      // lower case, no punctuation
    size_t begin = 0;   // offset in the original text
};
using Words = std::vector<Word>;

Words split(const std::string& text) {
    Words out;
    std::string cur;
    size_t start = 0;
    auto flush = [&] {
        if (cur.empty()) return;
        // Speech recognition writes these both ways.
        static const std::pair<const char*, size_t> joined[] = {{"screenrecord", 6}, {"screenrecording", 6}};
        for (auto& [j, at] : joined)
            if (cur == j) {
                out.push_back({cur.substr(0, at), start});
                cur.erase(0, at);
            }
        out.push_back({cur, start});
        cur.clear();
    };
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        const bool decimal = c == '.' && !cur.empty() && std::isdigit((unsigned char)cur.back()) && i + 1 < text.size() &&
                             std::isdigit((unsigned char)text[i + 1]);
        if (std::isalnum(c) || c >= 0x80 || decimal) {
            if (cur.empty()) start = i;
            cur += c < 0x80 ? (char)std::tolower(c) : (char)c;
        } else if (c != '\'') {
            flush();
        }
    }
    flush();
    return out;
}

bool one_of(const std::string& w, std::initializer_list<const char*> list) {
    return std::any_of(list.begin(), list.end(), [&](const char* s) { return w == s; });
}

// Matches the space-separated `phrase` at w[i]; returns the number of words, 0 if it does not match.
size_t at(const Words& w, size_t i, const char* phrase) {
    std::istringstream in(phrase);
    std::string p;
    size_t n = 0;
    while (in >> p) {
        if (i + n >= w.size() || w[i + n].w != p) return 0;
        ++n;
    }
    return n;
}

// The longest of `phrases` found at w[i].
size_t any_at(const Words& w, size_t i, std::initializer_list<const char*> phrases) {
    size_t best = 0;
    for (auto* p : phrases) best = std::max(best, at(w, i, p));
    return best;
}

std::string word(const Words& w, size_t i) { return i < w.size() ? w[i].w : std::string(); }

void strip_politeness(Words& w) {
    for (;;) {
        const size_t n = any_at(w, 0, {"please", "hey", "okay", "ok", "so", "now", "um", "uh", "computer", "can you", "could you",
                                       "would you", "will you", "i want you to", "i need you to", "i want to", "i would like to",
                                       "i would like you to", "id like to", "id like you to", "lets", "let us", "go ahead and",
                                       "just", "first", "quickly"});
        if (!n) break;
        w.erase(w.begin(), w.begin() + n);
    }
    for (;;) {
        if (!w.empty() && one_of(w.back().w, {"please", "now", "thanks"})) w.pop_back();
        else if (w.size() >= 2 && w[w.size() - 2].w == "thank" && w.back().w == "you") w.resize(w.size() - 2);
        else if (w.size() >= 2 && w[w.size() - 2].w == "for" && w.back().w == "me") w.resize(w.size() - 2);
        else break;
    }
}

// ---- durations

// A number written in digits or words at w[i]: returns the words used (0 = none).
size_t number_at(const Words& w, size_t i, double& out) {
    static const char* const ones[] = {"zero",    "one",     "two",       "three",    "four",     "five",    "six",
                                       "seven",   "eight",   "nine",      "ten",      "eleven",   "twelve",  "thirteen",
                                       "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
    static const char* const tens[] = {"twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
    const std::string s = word(w, i);
    if (s.empty()) return 0;
    if (std::isdigit((unsigned char)s[0]) && s.size() <= 6 &&
        std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) || c == '.'; })) {
        out = std::atof(s.c_str());
        return 1;
    }
    for (int t = 0; t < 8; ++t)
        if (s == tens[t]) {
            out = 20 + 10 * t;
            for (int o = 1; o < 10; ++o)
                if (word(w, i + 1) == ones[o]) {
                    out += o;
                    return 2;
                }
            return 1;
        }
    for (int o = 1; o < 20; ++o)
        if (s == ones[o]) {
            out = o;
            return 1;
        }
    if (size_t n = any_at(w, i, {"half a", "half an"})) { out = 0.5; return n; }
    if (size_t n = any_at(w, i, {"a couple of", "a couple"})) { out = 2; return n; }
    if (s == "a" || s == "an") { out = 1; return 1; }
    return 0;
}

double unit_seconds(const std::string& u) {
    if (one_of(u, {"second", "seconds", "sec", "secs"})) return 1;
    if (one_of(u, {"minute", "minutes", "min", "mins"})) return 60;
    if (one_of(u, {"hour", "hours"})) return 3600;
    return 0;
}

// "for one and a half minutes", "30 second", "for 1 minute and 10 seconds": removed from `w`, returned in seconds.
int take_duration(Words& w) {
    double total = 0;
    for (size_t i = 0; i < w.size();) {
        double n = 0, half = 0;
        size_t j = i;
        const size_t lead = any_at(w, j, {"for about", "for around", "for roughly", "for", "lasting"});
        j += lead;
        const size_t used = number_at(w, j, n);
        if (!used) { ++i; continue; }
        j += used;
        if (size_t h = at(w, j, "and a half")) { half = 0.5; j += h; }
        const double unit = unit_seconds(word(w, j));
        // "a second monitor" and "the one minute ..." are not durations.
        if (!unit || (word(w, j) == "second" && one_of(word(w, j + 1), {"monitor", "screen", "display"}))) { ++i; continue; }
        ++j;
        if (size_t h = at(w, j, "and a half")) { half = 0.5; j += h; }
        total += (n + half) * unit;
        if (word(w, j) == "and") {  // "... and 30 seconds"
            double m = 0;
            const size_t k = number_at(w, j + 1, m);
            if (k && unit_seconds(word(w, j + 1 + k))) {
                total += m * unit_seconds(word(w, j + 1 + k));
                j += 2 + k;
            }
        }
        if (word(w, j) == "long") ++j;
        w.erase(w.begin() + i, w.begin() + j);
    }
    return (int)std::llround(std::min(total, 24 * 3600.0));
}

// ---- the parts after the verb

std::string monitor_word(const std::string& s) {
    if (one_of(s, {"first", "1st"})) return "1";
    if (one_of(s, {"second", "2nd"})) return "2";
    if (one_of(s, {"third", "3rd"})) return "3";
    if (one_of(s, {"fourth", "4th"})) return "4";
    if (one_of(s, {"left", "leftmost"})) return "left";
    if (one_of(s, {"right", "rightmost"})) return "right";
    if (one_of(s, {"middle", "center", "centre"})) return "middle";
    if (one_of(s, {"primary", "main"})) return "primary";
    if (one_of(s, {"other", "next"})) return "other";
    return {};
}

bool screen_word(const std::string& s) { return one_of(s, {"screen", "monitor", "display"}); }

struct Parsed {
    nlohmann::json args = nlohmann::json::object();
    bool has_target = false;  // the request mentions the screen, a monitor, window or region
};

// Audio phrases. Returns the words used.
size_t audio_at(const Words& w, size_t i, nlohmann::json& args) {
    size_t j = i;
    bool on = true;
    if (size_t n = any_at(w, j, {"without", "with no", "no"})) { on = false; j += n; }
    else if (size_t m = any_at(w, j, {"with", "including", "plus", "and"})) j += m;
    else if (any_at(w, j, {"muted", "silently"})) {
        args["system_audio"] = false;
        args["microphone"] = false;
        return 1;
    }
    while (one_of(word(w, j), {"the", "my", "any", "a", "your"})) ++j;
    if (size_t n = any_at(w, j, {"mic", "microphone", "voice", "voiceover", "voice over", "narration", "commentary"})) {
        j += n;
        args["microphone"] = on;
    } else if (size_t m = any_at(w, j, {"system audio", "system sound", "computer audio", "computer sound", "desktop audio",
                                        "audio", "sound"})) {
        j += m;
        args["system_audio"] = on;
        if (!on && m == 1) args["microphone"] = false;  // "without sound"
    } else {
        return 0;
    }
    if (word(w, j) == "on") ++j;
    return j - i;
}

// Everything after the verb. False when a word is not understood.
bool parse_rest(const Words& w, size_t i, bool record, bool free_name, Parsed& p) {
    while (i < w.size()) {
        const std::string s = w[i].w;
        if (record) {
            if (size_t n = audio_at(w, i, p.args)) { i += n; continue; }
        } else if (size_t n = any_at(w, i, {"and copy it to the clipboard", "and copy it to my clipboard", "and copy it",
                                            "and copy that", "and copy to clipboard", "copy it to the clipboard",
                                            "copy to clipboard", "to the clipboard", "to my clipboard", "to clipboard",
                                            "into the clipboard", "on the clipboard", "on my clipboard", "copy it"})) {
            p.args["copy_to_clipboard"] = true;
            i += n;
            continue;
        }
        if (size_t n = any_at(w, i, {"region", "area", "selection", "portion", "section", "part of the screen",
                                     "part of my screen", "part of screen", "selected region", "selected area"})) {
            p.args["target"] = "region";
            p.has_target = true;
            i += n;
            continue;
        }
        const size_t hand = word(w, i + 1) == "hand" ? 1 : 0;
        if (const std::string m = monitor_word(s); !m.empty() && screen_word(word(w, i + 1 + hand))) {
            p.args["target"] = "monitor";
            p.args["monitor"] = m;
            p.has_target = true;
            i += 2 + hand;
            continue;
        }
        if (screen_word(s)) {
            double n = 0;
            const size_t skip = word(w, i + 1) == "number" ? 1 : 0;
            const size_t used = number_at(w, i + 1 + skip, n);
            if (used && n >= 1 && n <= 16 && n == std::floor(n) && word(w, i + 1 + skip) != "a") {
                p.args["target"] = "monitor";
                p.args["monitor"] = std::to_string((int)n);
                i += 1 + skip + used;
            } else {
                if (!p.args.contains("target")) p.args["target"] = "monitor";
                ++i;
            }
            p.has_target = true;
            continue;
        }
        if (one_of(s, {"desktop", "fullscreen"})) {
            if (!p.args.contains("target")) p.args["target"] = "monitor";
            p.has_target = true;
            ++i;
            continue;
        }
        if (s == "window") {
            p.args["target"] = "window";
            p.has_target = true;
            ++i;
            continue;
        }
        if (one_of(s, {"of", "the", "my", "a", "an", "it", "this", "that", "whole", "entire", "full", "current", "active",
                       "focused", "foreground", "video", "picture", "image", "clip", "on", "and", "select", "selected",
                       "choose", "drag", "draw", "let", "me", "i", "here", "one", "new", "also", "quick"})) {
            ++i;
            continue;
        }
        // A window by name: "the chrome window", or (when the request cannot mean anything else) "screen record chrome".
        size_t end = i;
        while (end < w.size() && end - i < 6 && !one_of(w[end].w, {"window", "app", "with", "without"})) ++end;
        const bool named = end < w.size() && one_of(w[end].w, {"window", "app"});
        if (!named && !(free_name && end == w.size())) return false;
        std::string name;
        for (size_t k = i; k < end; ++k) name += (name.empty() ? "" : " ") + w[k].w;
        p.args["target"] = "window";
        p.args["window"] = name;
        p.has_target = true;
        i = named ? end + 1 : end;
    }
    return true;
}

struct Verb {
    const char* phrase;
    bool record;
    bool needs_target;  // too general on its own ("record ...", "capture ...")
    bool explicit_;     // can only mean capturing the screen, so a bare window name may follow
};

const Verb kVerbs[] = {
    {"screen record", true, false, true},           {"screen recording", true, false, true},
    {"start screen record", true, false, true},     {"start screen recording", true, false, true},
    {"start a screen recording", true, false, true}, {"start the screen recording", true, false, true},
    {"start a screen record", true, false, true},   {"begin screen recording", true, false, true},
    {"begin a screen recording", true, false, true}, {"make a screen recording", true, false, true},
    {"take a screen recording", true, false, true}, {"do a screen recording", true, false, true},
    {"record a screen recording", true, false, true}, {"screencast", true, false, true},
    {"start a screencast", true, false, true},      {"start recording", true, false, false},
    {"begin recording", true, false, false},        {"start a recording", true, true, false},
    {"record", true, true, false},                  {"capture a video of", true, true, false},
    {"take a video of", true, true, false},         {"make a video of", true, true, false},
    {"capture video of", true, true, false},
    {"screenshot", false, false, true},             {"screen shot", false, false, true},
    {"take a screenshot", false, false, true},      {"take a screen shot", false, false, true},
    {"take screenshot", false, false, true},        {"grab a screenshot", false, false, true},
    {"grab a screen shot", false, false, true},     {"grab screenshot", false, false, true},
    {"capture a screenshot", false, false, true},   {"get a screenshot", false, false, true},
    {"make a screenshot", false, false, true},      {"take another screenshot", false, false, true},
    {"screen grab", false, false, true},            {"screen capture", false, false, true},
    {"take a screen grab", false, false, true},     {"take a screen capture", false, false, true},
    {"snip", false, false, false},                  {"take a snip", false, false, false},
    {"take a picture of", false, true, false},      {"capture", false, true, false},
    {"grab", false, true, false},
};

// The request without its "then do ..." part.
bool parse_capture(Words head, bool has_then, Command& out) {
    strip_politeness(head);
    const int seconds = take_duration(head);
    strip_politeness(head);
    const Verb* verb = nullptr;
    size_t used = 0;
    for (auto& v : kVerbs)
        if (size_t n = at(head, 0, v.phrase); n > used) {
            used = n;
            verb = &v;
        }
    if (!verb) return false;
    Parsed p;
    if (!parse_rest(head, used, verb->record, verb->explicit_ && has_then, p)) return false;
    if (verb->needs_target && !p.has_target) return false;
    if (seconds && !verb->record) return false;  // "screenshot in 5 seconds" etc. is for the AI
    if (seconds) p.args["duration_seconds"] = seconds;
    out.kind = verb->record ? Command::Kind::Record : Command::Kind::Screenshot;
    out.args = std::move(p.args);
    return true;
}

bool is_stop(const Words& w) {
    size_t i = any_at(w, 0, {"stop", "end", "finish", "cancel", "halt", "quit", "im done", "i am done", "done"});
    if (!i) return false;
    while (one_of(word(w, i), {"the", "my", "this", "that", "screen"})) ++i;
    const size_t n = any_at(w, i, {"recording", "screencast", "screen record", "record", "video recording", "capturing"});
    return n && i + n == w.size();
}

bool is_open_last(const Words& w, std::string& kind) {
    size_t i = any_at(w, 0, {"open up", "open", "show me", "show", "play back", "play", "view", "pull up", "bring up"});
    if (!i) return false;
    bool which = false;
    while (i < w.size() && one_of(w[i].w, {"the", "my", "that", "last", "latest", "newest", "recent", "previous", "most", "me"})) {
        which |= !one_of(w[i].w, {"my", "most", "me"});
        ++i;
    }
    size_t n = 0;
    if ((n = any_at(w, i, {"screen recording", "recording", "screencast", "video recording"}))) kind = "recording";
    else if ((n = any_at(w, i, {"screenshot", "screen shot", "screen grab", "snip"}))) kind = "screenshot";
    else if ((n = any_at(w, i, {"screen capture", "capture"}))) kind = "any";
    return which && n && i + n == w.size();
}

}  // namespace

Command parse_command(const std::string& text) {
    Command out;
    Words w = split(text);
    if (w.empty() || w.size() > 200) return out;

    {
        Words whole = w;
        strip_politeness(whole);
        if (is_stop(whole)) {
            out.kind = Command::Kind::Stop;
            return out;
        }
        std::string kind;
        if (is_open_last(whole, kind)) {
            out.kind = Command::Kind::OpenLast;
            out.args = {{"kind", kind}};
            return out;
        }
    }

    // Split at the first "then" / "after that" / "while you".
    size_t cut = w.size(), rest = w.size();
    for (size_t i = 1; i < w.size(); ++i) {
        const size_t n = any_at(w, i, {"and then", "then", "after that", "and after that", "after which", "while you"});
        if (!n) continue;
        cut = i;
        rest = i + n;
        break;
    }
    if (size_t n = any_at(w, rest, {"do the following", "do this", "do these", "do"})) rest += n;

    Words tail(w.begin() + rest, w.end());
    // "... then stop (the recording)" only says when to stop, which happens anyway.
    auto just_stop = [](Words t) {
        strip_politeness(t);
        if (!t.empty() && one_of(t.front().w, {"and", "then"})) t.erase(t.begin());
        return is_stop(t) || (t.size() <= 2 && any_at(t, 0, {"stop", "stop it"}) == t.size() && !t.empty());
    };
    size_t tail_end = tail.size();
    for (size_t i = 1; i < tail.size(); ++i)
        if (one_of(tail[i].w, {"then", "and"}) && just_stop(Words(tail.begin() + i, tail.end()))) {
            tail_end = i;
            if (i && one_of(tail[i - 1].w, {"and", "then"})) --tail_end;
            break;
        }
    const bool has_then = !tail.empty() && !just_stop(tail);

    if (!parse_capture(Words(w.begin(), w.begin() + cut), has_then, out)) return Command{};
    if (has_then) {
        const size_t from = tail.front().begin;
        const size_t to = tail_end < tail.size() ? tail[tail_end].begin : text.size();
        std::string s = text.substr(from, to - from);
        while (!s.empty() && (std::isspace((unsigned char)s.back()) || s.back() == ',' || s.back() == ';')) s.pop_back();
        out.then = s;
    }
    return out;
}

}  // namespace vc::tools::capture
