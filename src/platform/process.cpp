// Cross-platform child process runner. No shell is ever involved.
#include "platform/process.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace vc::platform {
namespace {

// Cuts `s` to at most `max` bytes without splitting a UTF-8 sequence.
void truncate_utf8(std::string& s, size_t max) {
    if (s.size() <= max) return;
    size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
}

// Stores child output, bounded: the first max_output bytes, or (keep_tail) roughly the last ones.
void collect(std::string& out, const char* data, size_t n, const ProcessOptions& opts) {
    if (opts.keep_tail) {
        out.append(data, n);
        if (out.size() > opts.max_output * 2 + 4096) out.erase(0, out.size() - opts.max_output);
    } else if (out.size() <= opts.max_output) {
        out.append(data, n);
    }
}

void finish_output(std::string& s, const ProcessOptions& opts) {
    if (!opts.keep_tail) return truncate_utf8(s, opts.max_output);
    if (s.size() <= opts.max_output) return;
    size_t from = s.size() - opts.max_output;
    while (from < s.size() && (static_cast<unsigned char>(s[from]) & 0xC0) == 0x80) ++from;
    s.erase(0, from);
}

#ifdef _WIN32

std::wstring widen_utf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// Quotes one argument following the CommandLineToArgvW / MSVCRT rules.
void append_quoted(std::wstring& out, const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) { out += a; return; }
    out += L'"';
    for (size_t i = 0;; ++i) {
        size_t bs = 0;
        while (i < a.size() && a[i] == L'\\') { ++bs; ++i; }
        if (i == a.size()) { out.append(bs * 2, L'\\'); break; }
        if (a[i] == L'"') { out.append(bs * 2 + 1, L'\\'); out += L'"'; }
        else { out.append(bs, L'\\'); out += a[i]; }
    }
    out += L'"';
}

struct CiLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_LESS_THAN;
    }
};

std::wstring build_env_block(const std::vector<std::pair<std::string, std::string>>& extra) {
    std::map<std::wstring, std::wstring, CiLess> vars;  // name -> "NAME=value"
    if (LPWCH env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            const wchar_t* eq = wcschr(p + 1, L'=');  // p+1: entries like "=C:=C:\" start with '='
            if (!eq) continue;
            vars[std::wstring(p, eq)] = p;
        }
        FreeEnvironmentStringsW(env);
    }
    for (auto& [k, v] : extra) {
        std::wstring name = widen_utf8(k);
        vars[name] = name + L"=" + widen_utf8(v);
    }
    std::wstring block;
    for (auto& [k, v] : vars) { block += v; block += L'\0'; }
    block += L'\0';
    return block;
}

ProcessResult run_impl(const std::vector<std::string>& argv, const ProcessOptions& opts) {
    ProcessResult r;
    if (argv.empty() || argv[0].empty()) { r.error = "empty command"; return r; }

    std::wstring cmd;
    for (size_t i = 0; i < argv.size(); ++i) {
        if (i) cmd += L' ';
        append_quoted(cmd, widen_utf8(argv[i]));
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_rd = nullptr, out_wr = nullptr, in_rd = nullptr, in_wr = nullptr;
    if (!CreatePipe(&out_rd, &out_wr, &sa, 0)) { r.error = "CreatePipe failed"; return r; }
    if (!CreatePipe(&in_rd, &in_wr, &sa, 0)) {
        CloseHandle(out_rd); CloseHandle(out_wr);
        r.error = "CreatePipe failed";
        return r;
    }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = out_wr;
    si.hStdError = out_wr;
    si.hStdInput = in_rd;
    si.wShowWindow = SW_HIDE;

    std::wstring env_block = build_env_block(opts.env);
    std::wstring cwd = widen_utf8(opts.working_dir);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, env_block.data(),
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    DWORD launch_err = GetLastError();
    CloseHandle(out_wr);
    CloseHandle(in_rd);
    if (!ok) {
        CloseHandle(out_rd); CloseHandle(in_wr);
        r.error = "could not start '" + argv[0] + "' (error " + std::to_string(launch_err) + ")";
        return r;
    }
    r.started = true;

    // Job object so a timeout also kills grandchildren and nothing outlives us.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
        AssignProcessToJobObject(job, pi.hProcess);  // may fail if we are already in a non-nestable job; harmless
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    std::thread writer;
    if (!opts.stdin_data.empty()) {
        writer = std::thread([in_wr, &opts] {
            const char* p = opts.stdin_data.data();
            size_t left = opts.stdin_data.size();
            while (left) {
                DWORD w = 0;
                if (!WriteFile(in_wr, p, (DWORD)std::min<size_t>(left, 65536), &w, nullptr) || !w) break;
                p += w; left -= w;
            }
            CloseHandle(in_wr);  // EOF for the child
        });
    } else {
        CloseHandle(in_wr);
        in_wr = nullptr;
    }

    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)std::max(opts.timeout_ms, 1);
    char buf[4096];
    auto pump = [&]() -> bool {  // returns true if something was read
        DWORD avail = 0;
        if (!PeekNamedPipe(out_rd, nullptr, 0, nullptr, &avail, nullptr) || !avail) return false;
        DWORD got = 0;
        if (!ReadFile(out_rd, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) return false;
        collect(r.output, buf, got, opts);  // always drain
        return true;
    };
    for (;;) {
        bool stop = opts.cancel && opts.cancel->load();
        if (!stop && pump() && GetTickCount64() <= deadline) continue;
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            while (pump()) {}
            break;
        }
        if (stop || GetTickCount64() > deadline) {
            (stop ? r.cancelled : r.timed_out) = true;
            if (job) TerminateJobObject(job, 1); else TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            while (pump()) {}
            break;
        }
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    r.exit_code = r.timed_out || r.cancelled ? -1 : (int)code;
    CloseHandle(pi.hProcess);
    CloseHandle(out_rd);  // unblocks a writer stuck on a full pipe (broken pipe)
    if (writer.joinable()) {
        // The child is gone, so the write fails promptly; CancelSynchronousIo covers a thread blocked in WriteFile.
        CancelSynchronousIo(writer.native_handle());
        writer.join();
    }
    if (job) CloseHandle(job);
    finish_output(r.output, opts);
    return r;
}

#else  // POSIX

ProcessResult run_impl(const std::vector<std::string>& argv, const ProcessOptions& opts) {
    ProcessResult r;
    if (argv.empty() || argv[0].empty()) { r.error = "empty command"; return r; }
    signal(SIGPIPE, SIG_IGN);

    int out_pipe[2], in_pipe[2], err_pipe[2];
    if (pipe(out_pipe) != 0) { r.error = "pipe failed"; return r; }
    if (pipe(in_pipe) != 0) { close(out_pipe[0]); close(out_pipe[1]); r.error = "pipe failed"; return r; }
    if (pipe(err_pipe) != 0) {
        for (int fd : {out_pipe[0], out_pipe[1], in_pipe[0], in_pipe[1]}) close(fd);
        r.error = "pipe failed";
        return r;
    }
    fcntl(err_pipe[1], F_SETFD, FD_CLOEXEC);  // closes on successful exec -> parent sees EOF

    std::vector<char*> args;
    for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        for (int fd : {out_pipe[0], out_pipe[1], in_pipe[0], in_pipe[1], err_pipe[0], err_pipe[1]}) close(fd);
        r.error = std::string("fork failed: ") + strerror(errno);
        return r;
    }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(in_pipe[0], 0);
        dup2(out_pipe[1], 1);
        dup2(out_pipe[1], 2);
        for (int fd : {out_pipe[0], out_pipe[1], in_pipe[0], in_pipe[1], err_pipe[0]}) close(fd);
        for (auto& [k, v] : opts.env) setenv(k.c_str(), v.c_str(), 1);
        if (!opts.working_dir.empty() && chdir(opts.working_dir.c_str()) != 0) {
            int e = errno;
            (void)!write(err_pipe[1], &e, sizeof(e));
            _exit(127);
        }
        execvp(args[0], args.data());
        int e = errno;
        (void)!write(err_pipe[1], &e, sizeof(e));
        _exit(127);
    }
    setpgid(pid, pid);  // also set from the parent to avoid a race
    close(out_pipe[1]);
    close(in_pipe[0]);
    close(err_pipe[1]);

    int exec_errno = 0;
    ssize_t n;
    do { n = read(err_pipe[0], &exec_errno, sizeof(exec_errno)); } while (n < 0 && errno == EINTR);
    close(err_pipe[0]);
    if (n > 0) {
        close(out_pipe[0]); close(in_pipe[1]);
        int st = 0;
        waitpid(pid, &st, 0);
        r.error = "could not start '" + argv[0] + "': " + strerror(exec_errno);
        return r;
    }
    r.started = true;

    int in_fd = in_pipe[1];
    size_t in_off = 0;
    if (opts.stdin_data.empty()) { close(in_fd); in_fd = -1; }
    else fcntl(in_fd, F_SETFL, fcntl(in_fd, F_GETFL) | O_NONBLOCK);

    int out_fd = out_pipe[0];
    auto now = [] { return std::chrono::steady_clock::now(); };
    auto deadline = now() + std::chrono::milliseconds(std::max(opts.timeout_ms, 1));
    char buf[4096];
    bool out_open = true;
    while (out_open) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now()).count();
        if (left <= 0) { r.timed_out = true; break; }
        if (opts.cancel && opts.cancel->load()) { r.cancelled = true; break; }
        pollfd fds[2];
        int nf = 0;
        fds[nf++] = {out_fd, POLLIN, 0};
        if (in_fd >= 0) fds[nf++] = {in_fd, POLLOUT, 0};
        int pr = poll(fds, nf, (int)std::min<long long>(left, opts.cancel ? 100 : 1000));
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) continue;
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t got = read(out_fd, buf, sizeof(buf));
            if (got > 0) collect(r.output, buf, (size_t)got, opts);
            else if (got == 0 || (errno != EINTR && errno != EAGAIN)) out_open = false;
        }
        if (in_fd >= 0 && nf > 1 && (fds[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
            ssize_t w = write(in_fd, opts.stdin_data.data() + in_off, opts.stdin_data.size() - in_off);
            if (w > 0) in_off += (size_t)w;
            if ((w < 0 && errno != EAGAIN && errno != EINTR) || in_off >= opts.stdin_data.size()) { close(in_fd); in_fd = -1; }
        }
    }
    if (in_fd >= 0) close(in_fd);
    close(out_fd);

    bool killed = r.timed_out || r.cancelled;
    if (killed) kill(-pid, SIGKILL);
    int status = 0;
    if (!killed) {
        // Output closed; the child normally exits right away, but guard against one that closed stdout and keeps running.
        for (;;) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) break;
            if (w < 0 && errno != EINTR) break;
            if (now() > deadline) { r.timed_out = true; kill(-pid, SIGKILL); waitpid(pid, &status, 0); break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    } else {
        waitpid(pid, &status, 0);
    }
    if (r.timed_out || r.cancelled) r.exit_code = -1;
    else if (WIFEXITED(status)) r.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) r.exit_code = 128 + WTERMSIG(status);
    finish_output(r.output, opts);
    return r;
}

#endif

}  // namespace

ProcessResult run_process(const std::vector<std::string>& argv, const ProcessOptions& opts) { return run_impl(argv, opts); }

}  // namespace vc::platform
