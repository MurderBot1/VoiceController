#pragma once
// Spoken screen recording / screenshot commands, recognised locally (no AI involved), so that "screen record then do ..."
// starts and stops the recording deterministically. Portable and free of OS calls.
#include <nlohmann/json.hpp>
#include <string>

namespace vc::tools::capture {

struct Command {
    enum class Kind { None, Record, Screenshot, Stop, OpenLast };
    Kind kind = Kind::None;
    // Arguments of the screen_record / screenshot tools; {"kind": ...} for OpenLast.
    nlohmann::json args = nlohmann::json::object();
    std::string then;  // "... then do <this>": the actions to run afterwards (in the user's own words)
};

// Only whole requests made of words this understands are recognised; everything else is Kind::None and goes to the AI.
Command parse_command(const std::string& text);

}  // namespace vc::tools::capture
