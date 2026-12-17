// Minimal POSIX implementation of platform::run_process (see src/platform/process.h).
// Only compiled when src/platform/process.cpp (the full implementation) does not exist in the tree; CMakeLists.txt
// drops this file automatically as soon as that file appears.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>

#include "platform/process.h"

extern char** environ;

namespace vc::platform {

ProcessResult run_process(const std::vector<std::string>& argv, const ProcessOptions& opts) {
    ProcessResult r;
    if (argv.empty()) { r.error = "empty command"; return r; }
    int out_pipe[2], in_pipe[2], err_pipe[2];
    if (pipe(out_pipe) != 0) { r.error = "pipe failed"; return r; }
    if (pipe(in_pipe) != 0) { close(out_pipe[0]); close(out_pipe[1]); r.error = "pipe failed"; return r; }
    if (pipe(err_pipe) != 0) { r.error = "pipe failed"; return r; }
    fcntl(err_pipe[1], F_SETFD, FD_CLOEXEC);  // closes on a successful exec; stays open (and we read an errno) if exec fails

    pid_t pid = fork();
    if (pid < 0) { r.error = "fork failed"; return r; }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(in_pipe[0], 0);
        dup2(out_pipe[1], 1);
        dup2(out_pipe[1], 2);
        close(in_pipe[0]); close(in_pipe[1]); close(out_pipe[0]); close(out_pipe[1]); close(err_pipe[0]);
        for (auto& [k, v] : opts.env) setenv(k.c_str(), v.c_str(), 1);
        if (!opts.working_dir.empty() && chdir(opts.working_dir.c_str()) != 0) _exit(126);
        std::vector<char*> args;
        for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
        args.push_back(nullptr);
        execvp(args[0], args.data());
        int e = errno;
        (void)!write(err_pipe[1], &e, sizeof(e));
        _exit(127);
    }
    close(in_pipe[0]); close(out_pipe[1]); close(err_pipe[1]);
    setpgid(pid, pid);
    signal(SIGPIPE, SIG_IGN);

    int exec_errno = 0;
    if (read(err_pipe[0], &exec_errno, sizeof(exec_errno)) == (ssize_t)sizeof(exec_errno)) {
        close(err_pipe[0]); close(in_pipe[1]); close(out_pipe[0]);
        waitpid(pid, nullptr, 0);
        r.error = "could not launch " + argv[0];
        return r;
    }
    close(err_pipe[0]);
    r.started = true;

    size_t written = 0;
    if (opts.stdin_data.empty()) { close(in_pipe[1]); in_pipe[1] = -1; }
    else fcntl(in_pipe[1], F_SETFL, O_NONBLOCK);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(opts.timeout_ms);
    bool out_open = true;
    while (out_open) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { r.timed_out = true; break; }
        pollfd fds[2] = {{out_pipe[0], POLLIN, 0}, {in_pipe[1], POLLOUT, 0}};
        int n = poll(fds, in_pipe[1] >= 0 ? 2 : 1, (int)std::min<long long>(left, 200));
        if (n < 0 && errno != EINTR) break;
        if (in_pipe[1] >= 0 && (fds[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
            ssize_t w = write(in_pipe[1], opts.stdin_data.data() + written, opts.stdin_data.size() - written);
            if (w > 0) written += (size_t)w;
            if (w < 0 && errno != EAGAIN && errno != EINTR) written = opts.stdin_data.size();
            if (written >= opts.stdin_data.size()) { close(in_pipe[1]); in_pipe[1] = -1; }
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            char buf[4096];
            ssize_t got = read(out_pipe[0], buf, sizeof(buf));
            if (got > 0) {
                if (r.output.size() < opts.max_output) r.output.append(buf, std::min((size_t)got, opts.max_output - r.output.size()));
            } else if (got == 0 || (errno != EINTR && errno != EAGAIN)) {
                out_open = false;
            }
        }
    }
    if (in_pipe[1] >= 0) close(in_pipe[1]);
    close(out_pipe[0]);
    if (r.timed_out) kill(-pid, SIGKILL);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) r.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) r.exit_code = 128 + WTERMSIG(status);
    return r;
}

}  // namespace vc::platform
