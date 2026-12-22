#pragma once
// A long-running child process we talk to line by line over stdin/stdout (used for MCP stdio servers).
// No shell is involved, except that Windows .cmd/.bat launchers (npx, uvx wrappers...) have to go through cmd.exe.
// Closing kills the whole process tree (job object on Windows, process group elsewhere).
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vc::platform {

class PipeProcess {
public:
    enum class Read { Line, Timeout, Closed };

    PipeProcess();
    ~PipeProcess();  // close()
    PipeProcess(const PipeProcess&) = delete;
    PipeProcess& operator=(const PipeProcess&) = delete;

    // argv[0] is resolved through PATH. `env` is added to the inherited environment.
    bool start(const std::vector<std::string>& argv, const std::vector<std::pair<std::string, std::string>>& env,
               const std::string& working_dir, std::string* error);
    // Queues `line` plus '\n' for the child's stdin (never blocks). False once the child is gone.
    bool write_line(const std::string& line);
    // Next line of the child's stdout, without the line ending.
    Read read_line(std::string& out, int timeout_ms);
    bool alive();
    std::string stderr_tail();  // the last couple of KB the child wrote to stderr
    // Closes stdin, gives the child a moment to exit, then kills it. Safe to call twice.
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vc::platform
