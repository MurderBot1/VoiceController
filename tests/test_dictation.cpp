// Dictation: transcript cleanup, binding clashes and delivery (with a fake typist - nothing is really typed).
#include <string>

#include "dictation/dictation.h"
#include "platform/hotkey.h"
#include "test.h"

using namespace vc;
using vc::platform::Binding;

namespace {

struct RecordingTypist : dictation::Typist {
    std::uint64_t focus = 7;
    bool password = false, ok = true;
    std::string typed;
    std::uint64_t focus_id() override { return focus; }
    bool focus_is_password() override { return password; }
    bool type(const std::string& t, std::string* error) override {
        if (!ok) {
            if (error) *error = "blocked";
            return false;
        }
        typed += t;
        return true;
    }
};

bool clash(const char* a, const char* b) {
    Binding x, y;
    Binding::parse(a, &x);
    Binding::parse(b, &y);
    return dictation::bindings_clash(x, y);
}

}  // namespace

TEST(dictation_cleanup_spacing_and_capitals) {
    using dictation::clean_transcript;
    CHECK(clean_transcript("  hello   world \r\n") == "Hello world");
    CHECK(clean_transcript("hello , world .") == "Hello, world.");
    CHECK(clean_transcript("It costs 3.5 dollars.") == "It costs 3.5 dollars.");
    CHECK(clean_transcript("") == "");
    CHECK(clean_transcript(" . ") == "");
}

TEST(dictation_cleanup_spoken_breaks) {
    using dictation::clean_transcript;
    CHECK(clean_transcript("Dear Sam, new line, thanks.") == "Dear Sam,\nThanks.");
    CHECK(clean_transcript("First part. New paragraph. second part.") == "First part.\n\nSecond part.");
    CHECK(clean_transcript("first newline second") == "First\nSecond");
    CHECK(clean_transcript("New line.") == "\n");
    CHECK(clean_transcript("Done. New line. New line.") == "Done.\n\n");
}

TEST(dictation_cleanup_keeps_literal_phrases) {
    using dictation::clean_transcript;
    CHECK(clean_transcript("we launched a new line of chairs") == "We launched a new line of chairs");
    CHECK(clean_transcript("Start the new paragraph here.") == "Start the new paragraph here.");
    CHECK(clean_transcript("something new, line it up") == "Something new, line it up");
    CHECK(clean_transcript("brand new") == "Brand new");
}

TEST(dictation_quotes_brackets_and_styles) {
    using dictation::clean_transcript;
    CHECK(clean_transcript("He said, start quote, hello there, end quote.") == "He said, \"hello there\".");
    CHECK(clean_transcript("Open quote hello. End quote.") == "\"Hello.\"");
    CHECK(clean_transcript("see open parenthesis page two close parenthesis now") == "See (page two) now");
    CHECK(clean_transcript("this is toggle bold very toggle bold important") == "This is **very** important");
    CHECK(clean_transcript("run toggle code make toggle code") == "Run `make`");
    CHECK(clean_transcript("Read the end quote carefully.") == "Read the end quote carefully.");
}

TEST(dictation_lists_carry_over) {
    using dictation::Result;
    RecordingTypist t;
    dictation::Format f;
    const auto say = [&](const char* text) {
        t.typed.clear();
        return dictation::deliver(t, text, 7, &f);
    };
    auto d = say("Toggle bullets.");
    CHECK(d.result == Result::Switched && d.notice == "Bullets on" && t.typed.empty());
    say("apples");
    CHECK(t.typed == "- Apples ");
    say("pears new line plums");
    CHECK(t.typed == "\n- Pears\n- Plums ");
    say("toggle bullets thanks");
    CHECK(t.typed == "\n\nThanks ");

    say("toggle numbers one new line two");
    CHECK(t.typed == "\n1. One\n2. Two ");
    say("toggle numbers");
    say("toggle boxes milk");
    CHECK(t.typed == "\n\n- [ ] Milk ");
}

TEST(dictation_open_quote_spans_two_dictations) {
    RecordingTypist t;
    dictation::Format f;
    const auto say = [&](const char* text, std::uint64_t window = 7) {
        t.typed.clear();
        t.focus = window;
        dictation::deliver(t, text, window, &f);
        return t.typed;
    };
    CHECK(say("she said open quote") == "She said \"");
    CHECK(say("wait") == "Wait");
    CHECK(say("for me end quote") == " For me\" ");

    say("toggle bullets");
    CHECK(say("hello", 8) == "Hello ");  // another window starts afresh
}

TEST(dictation_binding_clashes) {
    CHECK(clash("mouse:x1", "mouse:x1"));
    CHECK(!clash("mouse:x1", "mouse:x2"));
    CHECK(clash("key:f13", "key:f13"));
    CHECK(!clash("key:f13", "key:ctrl+f13"));
    CHECK(clash("key:rightalt", "key:rightalt"));
    CHECK(clash("key:leftctrl", "key:ctrl+d"));
    CHECK(!clash("key:leftshift", "key:ctrl+d"));
    CHECK(!clash("mouse:x1", "key:f13"));
}

TEST(dictation_delivery) {
    using dictation::Result;
    RecordingTypist t;
    auto d = dictation::deliver(t, "hello there.", 7);
    CHECK(d.result == Result::Typed && d.text == "Hello there." && t.typed == "Hello there. ");
    t.typed.clear();
    CHECK(dictation::deliver(t, "new line", 0).result == Result::Typed && t.typed == "\n");

    t.typed.clear();
    t.password = true;
    d = dictation::deliver(t, "hunter two", 7);
    CHECK(d.result == Result::Password && d.text.empty() && t.typed.empty());
    t.password = false;
    CHECK(dictation::deliver(t, "hello", 8).result == Result::FocusChanged && t.typed.empty());
    CHECK(dictation::deliver(t, "   ", 7).result == Result::Nothing && t.typed.empty());
    t.ok = false;
    d = dictation::deliver(t, "hello", 7);
    CHECK(d.result == Result::Failed && d.error == "blocked");
}
