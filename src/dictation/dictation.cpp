#include "dictation/dictation.h"

#include <algorithm>
#include <cctype>
#include <vector>

#include "platform/binding_matcher.h"

namespace vc::dictation {
namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
bool is_punct(char c) { return c == '.' || c == ',' || c == '!' || c == '?' || c == ';' || c == ':'; }

std::vector<std::string> split_words(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (is_space(c) || u < 0x20 || u == 0x7F) {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

// Lower-case word without its trailing punctuation; `tail` receives that punctuation.
std::string bare(const std::string& word, std::string* tail = nullptr) {
    size_t end = word.size();
    while (end > 0 && is_punct(word[end - 1])) --end;
    if (tail) *tail = word.substr(end);
    std::string out = word.substr(0, end);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// "a new line of products" is speech, not a command.
bool makes_literal(const std::string& previous_word) {
    static const char* const kWords[] = {"a",     "an",   "the",  "this",  "that", "each", "every", "another", "one",
                                         "our",   "your", "my",   "his",   "her",  "its",  "their", "whole",   "of"};
    std::string tail;
    const std::string w = bare(previous_word, &tail);
    if (!tail.empty()) return false;  // "That. New line." is a command
    return std::any_of(std::begin(kWords), std::end(kWords), [&](const char* k) { return w == k; });
}

}  // namespace

std::string clean_transcript(const std::string& raw) {
    const std::vector<std::string> words = split_words(raw);
    std::string out;
    bool line_start = true;
    for (size_t i = 0; i < words.size(); ++i) {
        std::string tail;
        const std::string w = bare(words[i], &tail);
        int breaks = 0;
        size_t used = 0;
        if (i == 0 || !makes_literal(words[i - 1])) {
            if (w == "newline") {
                breaks = 1;
                used = 1;
            } else if (w == "new" && tail.empty() && i + 1 < words.size()) {
                const std::string next = bare(words[i + 1]);
                if (next == "line") breaks = 1;
                else if (next == "paragraph") breaks = 2;
                if (breaks) used = 2;
            }
        }
        if (breaks) {
            out.append(static_cast<size_t>(breaks), '\n');  // punctuation the STT put after the command is dropped
            line_start = true;
            i += used - 1;
            continue;
        }
        if (w.empty()) {  // stray punctuation attaches to the previous word (and is dropped at the start of a line)
            if (!line_start) out += words[i];
            continue;
        }
        if (!line_start) out += ' ';
        std::string word = words[i];
        if (line_start) word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
        out += word;
        line_start = false;
    }
    return out;
}

bool bindings_clash(const platform::Binding& a, const platform::Binding& b) {
    using platform::Binding;
    using platform::BindingMatcher;
    if (!a.valid() || !b.valid() || a.kind != b.kind) return false;
    if (a.kind == Binding::Kind::Mouse) return a.mouse_button == b.mouse_button;
    if (a.key == b.key) return a.modifiers == b.modifiers || BindingMatcher::is_modifier_key(a.key);
    // A modifier bound on its own fires as soon as it goes down, before the rest of the other chord.
    return (BindingMatcher::modifier_bit(a.key) & b.modifiers) != 0 || (BindingMatcher::modifier_bit(b.key) & a.modifiers) != 0;
}

Delivery deliver(Typist& typist, const std::string& transcript, std::uint64_t expected_focus) {
    Delivery d;
    d.text = clean_transcript(transcript);
    if (d.text.empty()) return d;
    if (expected_focus && typist.focus_id() != expected_focus) {
        d.result = Result::FocusChanged;
        d.text.clear();
        return d;
    }
    if (typist.focus_is_password()) {
        d.result = Result::Password;
        d.text.clear();
        return d;
    }
    std::string out = d.text;
    if (out.back() != '\n') out += ' ';
    d.result = typist.type(out, &d.error) ? Result::Typed : Result::Failed;
    return d;
}

}  // namespace vc::dictation
