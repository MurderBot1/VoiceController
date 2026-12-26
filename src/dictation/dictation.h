#pragma once
// Dictation: a second push-to-talk binding whose speech is transcribed locally and typed into the focused window.
// No agent / LLM is involved. Portable logic here; the OS part is the Typist (typist_win.cpp, posix/typist_unix.cpp).
#include <cstdint>
#include <memory>
#include <string>

#include "platform/hotkey.h"

namespace vc::tools { class Registry; }

namespace vc::dictation {

struct Formatted {
    std::string text;           // what to type, without the trailing space
    bool toggled = false;       // a list or a style was switched
    bool ends_in_list = false;  // the last thing typed is a list item
};

// Light local cleanup of an STT transcript (spacing, capitalisation of the first letter of each line) plus the spoken
// commands: "new line", "new paragraph", "open quote" / "end quote", "open parenthesis" / "close parenthesis",
// "toggle bold" / "italics" / "code" and "toggle bullets" / "numbers" / "boxes". A command after "a", "the", ... is kept
// as words so ordinary speech is not eaten. Nothing stays switched on afterwards: whatever is still open is closed.
// `after_list`: the cursor is at the end of a list item from before, so what comes next goes below the list.
Formatted format_transcript(const std::string& raw, bool after_list = false);
std::string clean_transcript(const std::string& raw);  // format_transcript(raw).text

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

enum class Result { Typed, Nothing, Password, FocusChanged, Failed, Toggled };  // Toggled: nothing but a toggle was said

struct Delivery {
    Result result = Result::Nothing;
    std::string text;   // Typed: the cleaned text (without the trailing space)
    std::string error;  // Failed
};

// Cleans `transcript` and types it, unless the focus moved since `expected_focus` or a password field has focus.
// Where the last dictation left the cursor.
struct Cursor {
    std::uint64_t window = 0;
    bool after_list = false;
};

// A space is typed after the text (unless it ends in a line break) so consecutive dictations do not run together.
// `cursor` only changes when something was typed.
Delivery deliver(Typist& typist, const std::string& transcript, std::uint64_t expected_focus, Cursor* cursor = nullptr);

}  // namespace vc::dictation
