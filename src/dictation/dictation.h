#pragma once
// Dictation: a second push-to-talk binding whose speech is transcribed locally and typed into the focused window.
// No agent / LLM is involved. Portable logic here; the OS part is the Typist (typist_win.cpp, posix/typist_unix.cpp).
#include <cstdint>
#include <memory>
#include <string>

#include "platform/hotkey.h"

namespace vc::tools { class Registry; }

namespace vc::dictation {

// Markdown formatting that is switched on and off by voice and carries over from one dictation to the next.
struct Format {
    enum class List { None, Bullets, Numbers, Boxes };
    List list = List::None;
    int number = 0;           // last number typed in a numbered list
    int parens = 0;           // open parentheses
    bool quote = false, bold = false, italic = false, code = false;
    bool mid_line = false;    // the last thing typed did not end a line
    bool owed_space = false;  // no space was typed after it (something is still open)
    bool in_list = false;     // list items have been typed and not yet closed off
    bool list_ended = false;  // leave a blank line before whatever comes next
    std::uint64_t window = 0; // where all of the above applies

    bool open() const { return parens > 0 || quote || bold || italic || code; }
};

struct Formatted {
    std::string text;    // what to type, without the trailing space
    std::string notice;  // "Bullets on", ... when a list was switched
};

// Light local cleanup of an STT transcript (spacing, capitalisation of the first letter of each line) plus the spoken
// commands: "new line", "new paragraph", "open quote" / "end quote", "open parenthesis" / "close parenthesis",
// "toggle bold" / "italics" / "code" and "toggle bullets" / "numbers" / "boxes". A command after "a", "the", ... is kept
// as words so ordinary speech is not eaten.
Formatted format_transcript(const std::string& raw, Format& state);
std::string clean_transcript(const std::string& raw);  // format_transcript with nothing carried over

// True when two bindings react to the same physical input (or one is a modifier the other needs), so they cannot be
// used for two different things.
bool bindings_clash(const platform::Binding& a, const platform::Binding& b);

class Typist {
public:
    virtual ~Typist() = default;
    virtual std::uint64_t focus_id() = 0;    // identifies the focused window; 0 = unknown
    virtual bool focus_is_password() = 0;    // best effort: false when it cannot be told
    virtual bool type(const std::string& utf8, std::string* error) = 0;  // '\n' = line break
};

// Per-OS factory. `registry` is used by the Unix implementation (it types through the type_text tool).
std::unique_ptr<Typist> make_typist(tools::Registry& registry);

enum class Result { Typed, Nothing, Password, FocusChanged, Failed, Switched };  // Switched: only a list was turned on/off

struct Delivery {
    Result result = Result::Nothing;
    std::string text;   // Typed: the cleaned text (without the trailing space)
    std::string error;  // Failed
    std::string notice; // a list was switched on or off
};

// Cleans `transcript` and types it, unless the focus moved since `expected_focus` or a password field has focus.
// A space is typed after the text (unless it ends in a line break or something is still open) so consecutive dictations
// do not run together. `state` carries lists and open quotes over; it only changes when the delivery succeeds.
Delivery deliver(Typist& typist, const std::string& transcript, std::uint64_t expected_focus, Format* state = nullptr);

}  // namespace vc::dictation
