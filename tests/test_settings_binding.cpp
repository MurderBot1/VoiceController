// Windows Settings binding card: headless tests for the warning lines shown under the push-to-talk control.
#include <algorithm>
#include <string>
#include <vector>

#include "platform/hotkey.h"
#include "test.h"
#include "ui/settings.h"

using namespace vc;
using vc::platform::Binding;

namespace {

std::vector<Binding> parse_all(const std::string& s) { return Binding::parse_list(s); }

bool has_line(const std::vector<std::string>& lines, const std::string& needle) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; });
}

}  // namespace

TEST(binding_warnings_risky_mouse) {
    auto lines = binding_warning_lines(parse_all("mouse:left"), true);
    CHECK(lines.size() == 1);
    CHECK(has_line(lines, "Left click"));
    CHECK(has_line(lines, "this would trigger on every click"));

    auto right = binding_warning_lines(parse_all("mouse:right"), true);
    CHECK(right.size() == 1);
    CHECK(has_line(right, "this would trigger on every click"));

    CHECK(binding_warning_lines(parse_all("mouse:x1|mouse:middle"), true).empty());
}

TEST(binding_warnings_typing_key_only_when_blocking) {
    auto on = binding_warning_lines(parse_all("key:a"), true);
    CHECK(on.size() == 1);
    CHECK(has_line(on, "A"));
    CHECK(has_line(on, "typing that key will stop working in other apps"));

    CHECK(binding_warning_lines(parse_all("key:a"), false).empty());

    // Modifiers make the key safe: Ctrl+A does not block typing.
    CHECK(binding_warning_lines(parse_all("key:ctrl+a"), true).empty());
    // Digits and Space are typing keys too; F13 and mouse buttons are not.
    CHECK(binding_warning_lines(parse_all("key:5"), true).size() == 1);
    CHECK(binding_warning_lines(parse_all("key:space"), true).size() == 1);
    CHECK(binding_warning_lines(parse_all("key:f13|mouse:x2"), true).empty());
}

TEST(binding_warnings_duplicate_and_escape) {
    auto dup = binding_warning_lines(parse_all("mouse:x1|key:f13|mouse:x1"), true);
    CHECK(dup.size() == 1);
    CHECK(has_line(dup, "Mouse 4 (Back) is listed more than once"));
    // Only reported once even for three copies.
    CHECK(binding_warning_lines(parse_all("key:f13|key:f13|key:f13"), true).size() == 1);

    auto esc = binding_warning_lines(parse_all("key:escape"), true);
    CHECK(esc.size() == 1);
    CHECK(has_line(esc, "Escape"));
    // Escape with a modifier is a different binding.
    CHECK(binding_warning_lines(parse_all("key:ctrl+escape"), true).empty());
}

TEST(binding_warnings_combined) {
    auto lines = binding_warning_lines(parse_all("mouse:left|key:a|key:a|key:escape"), true);
    CHECK(lines.size() == 4);
    CHECK(has_line(lines, "this would trigger on every click"));
    CHECK(has_line(lines, "typing that key will stop working in other apps"));
    CHECK(has_line(lines, "is listed more than once"));
    CHECK(has_line(lines, "choose another key"));

    CHECK(binding_warning_lines({}, true).empty());
}
