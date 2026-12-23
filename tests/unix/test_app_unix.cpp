// The app-level OS glue: the PATH of a GUI process and dictation typing through the input tools.
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "dictation/dictation.h"
#include "posix/env_path.h"
#include "test.h"
#include "tools/registry.h"

using namespace vc;

TEST(path_of_a_gui_process_gains_the_user_folders_once) {
    CHECK(platform::augmented_path("/usr/bin:/bin", {"/usr/local/bin", "/bin"}) == "/usr/bin:/bin:/usr/local/bin");
    CHECK(platform::augmented_path("", {"/a", "/a"}) == "/a");
    // A folder that only starts like a listed one is still added.
    CHECK(platform::augmented_path("/usr/local/bin2", {"/usr/local/bin"}) == "/usr/local/bin2:/usr/local/bin");
}

TEST(dictation_types_line_breaks_as_shift_enter) {
    std::vector<std::string> calls;
    tools::Registry reg;
    auto record = [&calls](const char* name, const char* arg) {
        return tools::Tool{name, "", nlohmann::json::object(), tools::Tier::Safe,
                           [&calls, name, arg](const nlohmann::json& a) -> std::string {
                               calls.push_back(std::string(name) + ":" + a.value(arg, ""));
                               return "ok";
                           },
                           nullptr};
    };
    reg.add(record("type_text", "text"));
    reg.add(record("press_hotkey", "keys"));
    auto typist = dictation::make_typist(reg);
    std::string error;
    CHECK(typist->type("Hello\n\nworld ", &error));
    CHECK((calls == std::vector<std::string>{"type_text:Hello", "press_hotkey:shift+enter", "press_hotkey:shift+enter",
                                             "type_text:world "}));

    // Long text is split to fit the tool, never inside a UTF-8 character.
    calls.clear();
    std::string text;
    for (int i = 0; i < 1000; ++i) text += "\xc3\xa9";  // 2000 bytes
    CHECK(typist->type("a" + text, &error));
    std::string joined;
    for (const auto& c : calls) {
        const std::string part = c.substr(std::string("type_text:").size());
        CHECK(part.size() <= 1500 && (static_cast<unsigned char>(part[0]) & 0xC0) != 0x80);
        joined += part;
    }
    CHECK(joined == "a" + text);
}

TEST(dictation_reports_a_typing_error) {
    tools::Registry reg;  // no input tools
    std::string error;
    CHECK(!dictation::make_typist(reg)->type("hi", &error));
    CHECK(!error.empty());
}
