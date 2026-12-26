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

enum class List { None, Bullets, Numbers, Boxes };

enum class Command { None, Line, Paragraph, OpenQuote, CloseQuote, OpenParen, CloseParen, Bold, Italic, Code, Bullets, Numbers, Boxes };

struct Phrase {
    const char* words;
    Command command;
};

// Longer phrases come before the shorter ones they start with.
constexpr Phrase kPhrases[] = {
    {"toggle bullet points", Command::Bullets}, {"toggle numbered list", Command::Numbers},
    {"toggle check boxes", Command::Boxes},     {"new line", Command::Line},
    {"newline", Command::Line},                 {"new paragraph", Command::Paragraph},
    {"open quote", Command::OpenQuote},         {"open quotes", Command::OpenQuote},
    {"start quote", Command::OpenQuote},        {"start quotes", Command::OpenQuote},
    {"begin quote", Command::OpenQuote},        {"end quote", Command::CloseQuote},
    {"end quotes", Command::CloseQuote},        {"close quote", Command::CloseQuote},
    {"close quotes", Command::CloseQuote},      {"unquote", Command::CloseQuote},
    {"open parenthesis", Command::OpenParen},   {"open parentheses", Command::OpenParen},
    {"open paren", Command::OpenParen},         {"close parenthesis", Command::CloseParen},
    {"close parentheses", Command::CloseParen}, {"close paren", Command::CloseParen},
    {"toggle bold", Command::Bold},             {"toggle italics", Command::Italic},
    {"toggle italic", Command::Italic},         {"toggle code", Command::Code},
    {"toggle bullets", Command::Bullets},       {"toggle bullet", Command::Bullets},
    {"toggle numbers", Command::Numbers},       {"toggle numbering", Command::Numbers},
    {"toggle boxes", Command::Boxes},           {"toggle box", Command::Boxes},
    {"toggle checkboxes", Command::Boxes},      {"toggle checkbox", Command::Boxes},
};

// The command starting at words[i]; `used` receives how many words it takes and `tail` the punctuation after it.
Command command_at(const std::vector<std::string>& words, size_t i, size_t& used, std::string& tail) {
    for (const Phrase& p : kPhrases) {
        const std::vector<std::string> wanted = split_words(p.words);
        if (i + wanted.size() > words.size()) continue;
        bool match = true;
        std::string after;
        for (size_t k = 0; match && k < wanted.size(); ++k)  // no punctuation between the words of a command
            match = bare(words[i + k], &after) == wanted[k] && (k + 1 == wanted.size() || after.empty());
        if (!match) continue;
        used = wanted.size();
        tail = after;
        return p.command;
    }
    return Command::None;
}

class Writer {
public:
    explicit Writer(bool after_list) : after_list_(after_list), mid_line_(after_list) {}

    bool in_list() const { return list_ != List::None; }
    bool is_open(const std::string& mark) const {
        return std::any_of(open_.begin(), open_.end(), [&](const Open& o) { return o.mark == mark; });
    }

    void word(std::string w) {
        if (line_start_) w[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
        lead(space_);
        text_ += w;
        wrote(true);
        line_start_ = false;
    }

    void punctuation(const std::string& p) {  // attaches to the previous word (and is dropped at the start of a line)
        if (!line_start_) text_ += p;
    }

    void line_break(int count) {
        text_.append(static_cast<size_t>(count), '\n');
        mid_line_ = space_ = after_list_ = false;
        line_start_ = true;
        prefix_ = in_list();
    }

    // `mark` closes the pair: ")" for a parenthesis, the mark itself otherwise.
    void open(const char* mark, const char* closer) {
        lead(space_);
        const size_t before = text_.size();
        text_ += mark;
        wrote(false);
        open_.push_back({closer, before, text_.size()});
    }

    void close(const std::string& mark, std::string tail) {
        for (size_t i = open_.size(); i-- > 0;)
            if (open_[i].mark == mark) {
                open_.erase(open_.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        if (!text_.empty() && text_.back() == ',') text_.pop_back();  // the pause before "end quote"
        if (!text_.empty() && std::string(".!?").find(text_.back()) != std::string::npos) tail.clear();
        lead(false);
        text_ += mark + tail;
        wrote(true);
        line_start_ = false;
    }

    void toggle_list(List kind) {
        const bool on = list_ != kind;
        if (!on && item_typed_) blank_line_ = true;
        list_ = on ? kind : List::None;
        number_ = 0;
        item_typed_ = false;
        prefix_ = on;
        line_start_ = true;
        space_ = mid_line_ && !on;
    }

    // Closes what is still open (an opening mark with nothing after it is taken back) and returns the text.
    std::string finish() {
        size_t end = text_.size();
        while (end > 0 && text_[end - 1] == '\n') --end;
        const std::string breaks = text_.substr(end);
        text_.resize(end);
        while (!open_.empty()) {
            const Open o = open_.back();
            open_.pop_back();
            if (text_.size() == o.end) text_.resize(o.start);
            else text_ += o.mark;
        }
        while (!text_.empty() && text_.back() == ' ') text_.pop_back();
        return text_ + breaks;
    }

    bool ends_in_list() const { return item_typed_; }

private:
    struct Open {
        std::string mark;
        size_t start, end;  // of the opening mark in text_
    };

    // What goes before the next thing typed.
    void lead(bool space) {
        if (blank_line_ || (after_list_ && !in_list())) {  // below the list that just ended
            text_ += mid_line_ ? "\n\n" : "\n";
            blank_line_ = after_list_ = mid_line_ = space = false;
        }
        if (prefix_ || after_list_) {
            if (mid_line_) text_ += '\n';
            after_list_ = false;
            if (list_ == List::Bullets) text_ += "- ";
            else if (list_ == List::Boxes) text_ += "- [ ] ";
            else text_ += std::to_string(++number_) + ". ";
            prefix_ = false;
            item_typed_ = true;
            space = false;
        }
        if (space) text_ += ' ';
    }

    void wrote(bool space_next) {
        mid_line_ = true;
        space_ = space_next;
    }

    std::string text_;
    std::vector<Open> open_;
    List list_ = List::None;
    int number_ = 0;
    bool after_list_;          // still right after an earlier list
    bool mid_line_;
    bool space_ = false;       // a space is needed before the next word
    bool line_start_ = true;   // the next word gets a capital
    bool prefix_ = false;      // a list marker is due
    bool item_typed_ = false;  // the current list has items
    bool blank_line_ = false;  // a list was switched off
};

}  // namespace

Formatted format_transcript(const std::string& raw, bool after_list) {
    const std::vector<std::string> words = split_words(raw);
    Formatted out;
    Writer w(after_list);
    for (size_t i = 0; i < words.size(); ++i) {
        std::string tail;
        size_t used = 0;
        Command command = command_at(words, i, used, tail);
        const bool closes = (command == Command::CloseQuote && w.is_open("\"")) || (command == Command::CloseParen && w.is_open(")"));
        // In a list, items often end in "one" ("the red one, new line"), so that word does not protect a command there.
        const bool item_end = w.in_list() && i > 0 && bare(words[i - 1]) == "one";
        if (command != Command::None && !closes && !item_end && i > 0 && makes_literal(words[i - 1])) command = Command::None;
        // "Bold", "italics" and "code" open and close with the same words.
        auto style = [&](const char* mark) {
            if (w.is_open(mark)) w.close(mark, tail);
            else w.open(mark, mark);
            out.toggled = true;
        };
        auto list = [&](List kind) {
            w.toggle_list(kind);
            out.toggled = true;
        };
        switch (command) {
        case Command::Line: w.line_break(1); break;
        case Command::Paragraph: w.line_break(2); break;
        case Command::OpenQuote: w.open("\"", "\""); break;
        case Command::CloseQuote: w.close("\"", tail); break;
        case Command::OpenParen: w.open("(", ")"); break;
        case Command::CloseParen: w.close(")", tail); break;
        case Command::Bold: style("**"); break;
        case Command::Italic: style("*"); break;
        case Command::Code: style("`"); break;
        case Command::Bullets: list(List::Bullets); break;
        case Command::Numbers: list(List::Numbers); break;
        case Command::Boxes: list(List::Boxes); break;
        case Command::None: {
            std::string punct;
            if (bare(words[i], &punct).empty()) w.punctuation(words[i]);
            else w.word(words[i]);
            continue;
        }
        }
        i += used - 1;
    }
    out.text = w.finish();
    out.ends_in_list = w.ends_in_list();
    return out;
}

std::string clean_transcript(const std::string& raw) { return format_transcript(raw).text; }

bool bindings_clash(const platform::Binding& a, const platform::Binding& b) {
    using platform::Binding;
    using platform::BindingMatcher;
    if (!a.valid() || !b.valid() || a.kind != b.kind) return false;
    if (a.kind == Binding::Kind::Mouse) return a.mouse_button == b.mouse_button;
    if (a.key == b.key) return a.modifiers == b.modifiers || BindingMatcher::is_modifier_key(a.key);
    // A modifier bound on its own fires as soon as it goes down, before the rest of the other chord.
    return (BindingMatcher::modifier_bit(a.key) & b.modifiers) != 0 || (BindingMatcher::modifier_bit(b.key) & a.modifiers) != 0;
}

Delivery deliver(Typist& typist, const std::string& transcript, std::uint64_t expected_focus, Cursor* cursor) {
    Delivery d;
    const bool after_list = cursor && cursor->after_list && cursor->window == expected_focus;
    const Formatted f = format_transcript(transcript, after_list);
    d.text = f.text;
    if (d.text.empty()) {
        if (f.toggled) d.result = Result::Toggled;
        return d;
    }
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
    if (cursor && d.result == Result::Typed) *cursor = {expected_focus, f.ends_in_list};
    return d;
}

}  // namespace vc::dictation
