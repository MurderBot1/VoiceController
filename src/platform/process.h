#pragma once
// Cross-platform child process runner (Windows: CreateProcess; macOS/Linux: fork/exec). No shell is involved:
// the command is an argv vector, so argument values can never be interpreted as shell syntax.
#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace vc::platform {

struct ProcessResult {
    bool started = false;     // false if the executable could not be launched at all
    bool timed_out = false;   // killed after timeout_ms
    int exit_code = -1;
    std::string output;       // stdout + stderr interleaved, UTF-8, truncated to max_output bytes
    bool cancelled = false;   // killed because *cancel became true
    std::string error;        // launch error description when !started
};

struct ProcessOptions {
    int timeout_ms = 20000;
    size_t max_output = 4000;
    std::string stdin_data;   // written to the child's stdin, then closed
    std::string working_dir;  // empty = inherit
    bool keep_tail = false;   // when truncating, keep the end of the output instead of the start
    const std::atomic<bool>* cancel = nullptr;  // kill the child when this becomes true
    std::vector<std::pair<std::string, std::string>> env;  // extra environment variables
};

// argv[0] is resolved through PATH when it has no directory part.
ProcessResult run_process(const std::vector<std::string>& argv, const ProcessOptions& opts = {});

}  // namespace vc::platform
