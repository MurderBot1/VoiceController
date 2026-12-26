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
    explicit Writer(Format& s) : s_(s), mid_line_(s.mid_line), space_(s.owed_space) { start_item(); }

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
        mid_line_ = space_ = false;
        line_start_ = true;
        opened_ = false;
        prefix_ = s_.list != Format::List::None;
    }

    void open(const char* mark) {
        lead(space_);
        text_ += mark;
        wrote(false);
        opened_ = true;
    }

    void close(const char* mark, std::string tail) {
        if (!text_.empty() && text_.back() == ',') text_.pop_back();  // the pause before "end quote"
        if (!text_.empty() && std::string(".!?").find(text_.back()) != std::string::npos) tail.clear();
        lead(false);
        text_ += mark + tail;
        wrote(true);
        line_start_ = false;
    }

    std::string list(Format::List kind) {
        const char* name = kind == Format::List::Bullets ? "Bullets" : kind == Format::List::Numbers ? "Numbered list" : "Checkboxes";
        const bool on = s_.list != kind;
        s_.list = on ? kind : Format::List::None;
        s_.number = 0;
        if (!on) {
            s_.list_ended = s_.list_ended || s_.in_list;
            s_.in_list = false;
        }
        prefix_ = on;
        line_start_ = true;
        space_ = mid_line_ && !on;
        return std::string(name) + (on ? " on" : " off");
    }

    // Records how the typing ends and returns the text.
    std::string finish() {
        if (!text_.empty()) {
            s_.mid_line = text_.back() != '\n';
            s_.owed_space = s_.mid_line && !opened_ && s_.open();
        }
        return text_;
    }


private:
    // Each dictation in a list is an item of its own, unless it continues a quote or the like.
    void start_item() { prefix_ = s_.list != Format::List::None && !(s_.open() && mid_line_); }

    // What goes before the next thing typed.
    void lead(bool space) {
        if (s_.list_ended) {
            if (mid_line_) text_ += "\n\n";
            else text_ += '\n';
            s_.list_ended = mid_line_ = space = false;
        }
        if (prefix_) {
            if (mid_line_) text_ += '\n';
            if (s_.list == Format::List::Bullets) text_ += "- ";
            else if (s_.list == Format::List::Boxes) text_ += "- [ ] ";
            else text_ += std::to_string(++s_.number) + ". ";
            prefix_ = false;
            s_.in_list = true;
            space = false;
        }
        if (space) text_ += ' ';
    }

    void wrote(bool space_next) {
        mid_line_ = true;
        space_ = space_next;
        opened_ = false;
    }

    Format& s_;
    std::string text_;
    bool mid_line_;
    bool space_;               // a space is needed before the next word
    bool line_start_ = true;   // the next word gets a capital
    bool prefix_ = false;      // a list marker is due
    bool opened_ = false;      // the last thing typed was an opening mark
};

}  // namespace

Formatted format_transcript(const std::string& raw, Format& state) {
    const std::vector<std::string> words = split_words(raw);
    Formatted out;
    Writer w(state);
    for (size_t i = 0; i < words.size(); ++i) {
        std::string tail;
        size_t used = 0;
        Command command = command_at(words, i, used, tail);
        const bool closes = (command == Command::CloseQuote && state.quote) || (command == Command::CloseParen && state.parens > 0);
        // In a list, items often end in "one" ("the red one, new line"), so that word does not protect a command there.
        const bool item_end = state.list != Format::List::None && i > 0 && bare(words[i - 1]) == "one";
        if (command != Command::None && !closes && !item_end && i > 0 && makes_literal(words[i - 1])) command = Command::None;
        // "Bold", "italics" and "code" open and close with the same words.
        auto pair = [&](bool& on, const char* mark) {
            on = !on;
            if (on) w.open(mark);
            else w.close(mark, tail);
        };
        switch (command) {
        case Command::Line: w.line_break(1); break;
        case Command::Paragraph: w.line_break(2); break;
        case Command::OpenQuote: state.quote = true; w.open("\""); break;
        case Command::CloseQuote: state.quote = false; w.close("\"", tail); break;
        case Command::OpenParen: ++state.parens; w.open("("); break;
        case Command::CloseParen: state.parens = std::max(0, state.parens - 1); w.close(")", tail); break;
        case Command::Bold: pair(state.bold, "**"); break;
        case Command::Italic: pair(state.italic, "*"); break;
        case Command::Code: pair(state.code, "`"); break;
        case Command::Bullets: out.notice = w.list(Format::List::Bullets); break;
        case Command::Numbers: out.notice = w.list(Format::List::Numbers); break;
        case Command::Boxes: out.notice = w.list(Format::List::Boxes); break;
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
    return out;
}

std::string clean_transcript(const std::string& raw) {
    Format state;
    return format_transcript(raw, state).text;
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

Delivery deliver(Typist& typist, const std::string& transcript, std::uint64_t expected_focus, Format* state) {
    Delivery d;
    Format next = state ? *state : Format{};
    if (next.window && expected_focus && next.window != expected_focus) next = Format{};  // another window: start afresh
    next.window = expected_focus;
    const Formatted f = format_transcript(transcript, next);
    d.text = f.text;
    d.notice = f.notice;
    if (d.text.empty() && d.notice.empty()) return d;
    if (expected_focus && typist.focus_id() != expected_focus) {
        d.result = Result::FocusChanged;
        d.text.clear();
        return d;
    }
    if (d.text.empty()) {
        d.result = Result::Switched;
    } else {
        if (typist.focus_is_password()) {
            d.result = Result::Password;
            d.text.clear();
            return d;
        }
        std::string out = d.text;
        if (out.back() != '\n' && !next.owed_space && !(next.open() && std::string("\"(*`").find(out.back()) != std::string::npos))
            out += ' ';
        d.result = typist.type(out, &d.error) ? Result::Typed : Result::Failed;
    }
    if (state && d.result != Result::Failed) *state = next;
    return d;
}

}  // namespace vc::dictation
