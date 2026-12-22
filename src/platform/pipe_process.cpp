#include "platform/pipe_process.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace vc::platform {
namespace {

constexpr size_t kMaxLine = 8 * 1024 * 1024;  // a longer "line" is not a message we could use
constexpr size_t kMaxQueued = 1000;           // oldest lines are dropped if nobody reads (chatty notifications)
constexpr size_t kErrTail = 2048;

#ifdef _WIN32
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// CommandLineToArgvW / MSVCRT quoting. `always` also protects cmd.exe metacharacters.
void append_quoted(std::wstring& out, const std::wstring& a, bool always) {
    if (!always && !a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) { out += a; return; }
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
using EnvMap = std::map<std::wstring, std::wstring, CiLess>;

EnvMap environment(const std::vector<std::pair<std::string, std::string>>& extra) {
    EnvMap vars;
    if (LPWCH env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            const wchar_t* eq = wcschr(p + 1, L'=');
            if (eq) vars[std::wstring(p, eq)] = eq + 1;
        }
        FreeEnvironmentStringsW(env);
    }
    for (auto& [k, v] : extra) vars[wide(k)] = wide(v);
    return vars;
}

// CreateProcess only appends ".exe"; launchers such as npx are "npx.cmd", so search PATH ourselves.
std::wstring resolve_program(const std::wstring& name, const EnvMap& env) {
    const bool has_dir = name.find_first_of(L"\\/:") != std::wstring::npos;
    const size_t slash = name.find_last_of(L"\\/");
    const bool has_ext = name.find(L'.', slash == std::wstring::npos ? 0 : slash) != std::wstring::npos;
    auto found = [](const std::wstring& p) {
        DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
    };
    auto try_in = [&](const std::wstring& base) -> std::wstring {
        if (has_ext && found(base)) return base;
        for (const wchar_t* ext : {L".exe", L".com", L".cmd", L".bat"})
            if (found(base + ext)) return base + ext;
        return {};
    };
    if (has_dir) return try_in(name);
    auto it = env.find(L"PATH");
    std::wstring path = it == env.end() ? L"" : it->second;
    for (size_t start = 0; start < path.size();) {
        size_t end = path.find(L';', start);
        if (end == std::wstring::npos) end = path.size();
        std::wstring dir = path.substr(start, end - start);
        start = end + 1;
        dir.erase(std::remove(dir.begin(), dir.end(), L'"'), dir.end());
        if (dir.empty()) continue;
        if (dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
        std::wstring hit = try_in(dir + name);
        if (!hit.empty()) return hit;
    }
    return {};
}
#endif

}  // namespace

struct PipeProcess::Impl {
    std::mutex mu;
    std::condition_variable cv, out_cv;
    std::deque<std::string> lines, outbox;
    std::string partial, err;
    bool skipping = false;   // discarding an over-long line
    bool eof = false;        // stdout closed
    std::atomic<bool> closing{false};
    bool started = false, closed = false;
    std::thread reader, writer, err_reader;
#ifdef _WIN32
    HANDLE process = nullptr, job = nullptr, in_wr = nullptr, out_rd = nullptr, err_rd = nullptr;
#else
    pid_t pid = -1;
    int in_fd = -1, out_fd = -1, err_fd = -1;
    bool reaped = false;
#endif

    void feed(const char* p, size_t n) {
        std::lock_guard<std::mutex> lk(mu);
        for (size_t i = 0; i < n; ++i) {
            if (p[i] == '\n') {
                if (!skipping) {
                    if (!partial.empty() && partial.back() == '\r') partial.pop_back();
                    if (!partial.empty()) lines.push_back(std::move(partial));
                    if (lines.size() > kMaxQueued) lines.pop_front();
                }
                partial.clear();
                skipping = false;
            } else if (!skipping) {
                partial += p[i];
                if (partial.size() > kMaxLine) { partial.clear(); skipping = true; }
            }
        }
        cv.notify_all();
    }
    void feed_err(const char* p, size_t n) {
        std::lock_guard<std::mutex> lk(mu);
        err.append(p, n);
        if (err.size() > kErrTail) err.erase(0, err.size() - kErrTail);
    }
    void set_eof() {
        std::lock_guard<std::mutex> lk(mu);
        eof = true;
        cv.notify_all();
    }
    bool next_outgoing(std::string& s) {
        std::unique_lock<std::mutex> lk(mu);
        out_cv.wait(lk, [&] { return closing.load() || !outbox.empty(); });
        if (outbox.empty()) return false;
        s = std::move(outbox.front());
        outbox.pop_front();
        return true;
    }
    bool running() {
#ifdef _WIN32
        return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
#else
        std::lock_guard<std::mutex> lk(mu);
        if (pid < 0 || reaped) return false;
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == pid) reaped = true;
        return !reaped;
#endif
    }
};

PipeProcess::PipeProcess() : impl_(std::make_unique<Impl>()) {}
PipeProcess::~PipeProcess() { close(); }

#ifdef _WIN32

bool PipeProcess::start(const std::vector<std::string>& argv, const std::vector<std::pair<std::string, std::string>>& env,
                        const std::string& working_dir, std::string* error) {
    Impl& m = *impl_;
    auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
    if (m.started || argv.empty() || argv[0].empty()) return fail("empty command");

    EnvMap vars = environment(env);
    std::wstring program = resolve_program(wide(argv[0]), vars);
    if (program.empty()) return fail("program '" + argv[0] + "' was not found on PATH");
    std::wstring ext = program.size() >= 4 ? program.substr(program.size() - 4) : L"";
    const bool batch = _wcsicmp(ext.c_str(), L".cmd") == 0 || _wcsicmp(ext.c_str(), L".bat") == 0;

    std::wstring cmd, application = program;
    append_quoted(cmd, program, batch);
    for (size_t i = 1; i < argv.size(); ++i) {
        if (batch && argv[i].find_first_of("\"\r\n%") != std::string::npos)
            return fail("arguments of a .cmd/.bat launcher may not contain quotes, percent signs or line breaks");
        cmd += L' ';
        append_quoted(cmd, wide(argv[i]), batch);
    }
    if (batch) {
        wchar_t sys[MAX_PATH] = L"";
        GetSystemDirectoryW(sys, MAX_PATH);
        application = std::wstring(sys) + L"\\cmd.exe";
        cmd = L"\"" + application + L"\" /d /s /c \"" + cmd + L"\"";
    }

    std::wstring block;
    for (auto& [k, v] : vars) { block += k + L"=" + v; block += L'\0'; }
    block += L'\0';

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE child_in = nullptr, child_out = nullptr, child_err = nullptr;
    auto close_all = [&] {
        for (HANDLE* h : {&child_in, &child_out, &child_err, &m.in_wr, &m.out_rd, &m.err_rd})
            if (*h) { CloseHandle(*h); *h = nullptr; }
    };
    if (!CreatePipe(&child_in, &m.in_wr, &sa, 0) || !CreatePipe(&m.out_rd, &child_out, &sa, 0) ||
        !CreatePipe(&m.err_rd, &child_err, &sa, 0)) {
        close_all();
        return fail("CreatePipe failed");
    }
    for (HANDLE h : {m.in_wr, m.out_rd, m.err_rd}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);

    // Inherit exactly these three handles, so two servers never hold each other's pipes open.
    HANDLE inherit[3] = {child_in, child_out, child_err};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<unsigned char> attr_buf(attr_size);
    auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) { close_all(); return fail("process setup failed"); }
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.hStdInput = child_in;
    si.StartupInfo.hStdOutput = child_out;
    si.StartupInfo.hStdError = child_err;
    si.StartupInfo.wShowWindow = SW_HIDE;
    si.lpAttributeList = attrs;

    std::wstring cwd = wide(working_dir);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(application.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                             block.data(), cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);
    DWORD launch_err = GetLastError();
    DeleteProcThreadAttributeList(attrs);
    if (!ok) {
        close_all();
        return fail("could not start '" + argv[0] + "' (error " + std::to_string(launch_err) + ")");
    }
    for (HANDLE* h : {&child_in, &child_out, &child_err}) { CloseHandle(*h); *h = nullptr; }

    m.job = CreateJobObjectW(nullptr, nullptr);
    if (m.job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(m.job, JobObjectExtendedLimitInformation, &li, sizeof(li));
        AssignProcessToJobObject(m.job, pi.hProcess);
    }
    m.process = pi.hProcess;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    m.started = true;

    m.reader = std::thread([&m] {
        char buf[8192];
        DWORD got = 0;
        while (ReadFile(m.out_rd, buf, sizeof(buf), &got, nullptr) && got) m.feed(buf, got);
        m.set_eof();
    });
    m.err_reader = std::thread([&m] {
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(m.err_rd, buf, sizeof(buf), &got, nullptr) && got) m.feed_err(buf, got);
    });
    m.writer = std::thread([&m] {
        std::string s;
        while (m.next_outgoing(s)) {
            size_t off = 0;
            while (off < s.size()) {
                DWORD w = 0;
                if (!WriteFile(m.in_wr, s.data() + off, (DWORD)std::min<size_t>(s.size() - off, 65536), &w, nullptr) || !w) return;
                off += w;
            }
        }
    });
    return true;
}

void PipeProcess::close() {
    Impl& m = *impl_;
    if (!m.started || m.closed) return;
    m.closed = true;
    { std::lock_guard<std::mutex> lk(m.mu); m.closing = true; }
    m.out_cv.notify_all();
    // Joins a pipe thread, cancelling its blocking read/write until it notices.
    auto join = [](std::thread& t) {
        if (!t.joinable()) return;
        HANDLE h = (HANDLE)t.native_handle();
        while (WaitForSingleObject(h, 20) == WAIT_TIMEOUT) CancelSynchronousIo(h);
        t.join();
    };
    // Closing stdin is the graceful shutdown signal. The writer may be stuck in WriteFile, so stop it first.
    if (m.writer.joinable() && WaitForSingleObject((HANDLE)m.writer.native_handle(), 200) == WAIT_TIMEOUT)
        CancelSynchronousIo((HANDLE)m.writer.native_handle());
    join(m.writer);
    CloseHandle(m.in_wr);
    WaitForSingleObject(m.process, 1000);
    if (m.job) TerminateJobObject(m.job, 1);
    else TerminateProcess(m.process, 1);
    WaitForSingleObject(m.process, 2000);
    join(m.reader);
    join(m.err_reader);
    CloseHandle(m.out_rd);
    CloseHandle(m.err_rd);
    CloseHandle(m.process);
    m.process = nullptr;
    if (m.job) CloseHandle(m.job);
}

#else  // POSIX

bool PipeProcess::start(const std::vector<std::string>& argv, const std::vector<std::pair<std::string, std::string>>& env,
                        const std::string& working_dir, std::string* error) {
    Impl& m = *impl_;
    auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
    if (m.started || argv.empty() || argv[0].empty()) return fail("empty command");
    signal(SIGPIPE, SIG_IGN);

    // Everything the child needs is built before fork(): only async-signal-safe calls are allowed after it.
    std::map<std::string, std::string> vars;
    for (char** e = environ; e && *e; ++e) {
        const char* eq = strchr(*e, '=');
        if (eq) vars[std::string(static_cast<const char*>(*e), eq)] = eq + 1;
    }
    for (auto& [k, v] : env) vars[k] = v;
    std::vector<std::string> env_strings;
    for (auto& [k, v] : vars) env_strings.push_back(k + "=" + v);
    std::vector<char*> envp, args;
    for (auto& s : env_strings) envp.push_back(s.data());
    envp.push_back(nullptr);
    for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);

    int p[4][2];  // stdin, stdout, stderr, exec-status
    for (int i = 0; i < 4; ++i) {
        if (pipe(p[i]) != 0) {
            for (int k = 0; k < i; ++k) { ::close(p[k][0]); ::close(p[k][1]); }
            return fail("pipe failed");
        }
        fcntl(p[i][0], F_SETFD, FD_CLOEXEC);
        fcntl(p[i][1], F_SETFD, FD_CLOEXEC);
    }
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        dup2(p[0][0], 0);
        dup2(p[1][1], 1);
        dup2(p[2][1], 2);
        if (working_dir.empty() || chdir(working_dir.c_str()) == 0) {
            environ = envp.data();
            execvp(args[0], args.data());
        }
        int e = errno;
        (void)!write(p[3][1], &e, sizeof(e));
        _exit(127);
    }
    ::close(p[0][0]);
    ::close(p[1][1]);
    ::close(p[2][1]);
    ::close(p[3][1]);
    int exec_errno = 0;
    ssize_t n = 0;
    if (pid > 0) do { n = read(p[3][0], &exec_errno, sizeof(exec_errno)); } while (n < 0 && errno == EINTR);
    ::close(p[3][0]);
    if (pid < 0 || n > 0) {
        if (pid > 0) { int st = 0; waitpid(pid, &st, 0); }
        ::close(p[0][1]);
        ::close(p[1][0]);
        ::close(p[2][0]);
        return fail("could not start '" + argv[0] + "': " + strerror(pid < 0 ? errno : exec_errno));
    }
    setpgid(pid, pid);
    m.pid = pid;
    m.in_fd = p[0][1];
    m.out_fd = p[1][0];
    m.err_fd = p[2][0];
    fcntl(m.in_fd, F_SETFL, fcntl(m.in_fd, F_GETFL) | O_NONBLOCK);
    m.started = true;

    auto drain = [&m](int fd, bool is_err) {
        char buf[4096];
        while (!m.closing) {
            pollfd f{fd, POLLIN, 0};
            if (poll(&f, 1, 100) <= 0) continue;
            ssize_t got = read(fd, buf, sizeof(buf));
            if (got > 0) { if (is_err) m.feed_err(buf, (size_t)got); else m.feed(buf, (size_t)got); }
            else if (got == 0 || (errno != EINTR && errno != EAGAIN)) break;
        }
        if (!is_err) m.set_eof();
    };
    m.reader = std::thread(drain, m.out_fd, false);
    m.err_reader = std::thread(drain, m.err_fd, true);
    m.writer = std::thread([&m] {
        std::string s;
        while (m.next_outgoing(s)) {
            size_t off = 0;
            while (off < s.size()) {
                pollfd f{m.in_fd, POLLOUT, 0};
                if (poll(&f, 1, 100) <= 0) { if (m.closing) return; continue; }
                ssize_t w = write(m.in_fd, s.data() + off, s.size() - off);
                if (w > 0) off += (size_t)w;
                else if (errno != EAGAIN && errno != EINTR) return;
            }
        }
    });
    return true;
}

void PipeProcess::close() {
    Impl& m = *impl_;
    if (!m.started || m.closed) return;
    m.closed = true;
    { std::lock_guard<std::mutex> lk(m.mu); m.closing = true; }
    m.out_cv.notify_all();
    if (m.writer.joinable()) m.writer.join();
    ::close(m.in_fd);
    for (int i = 0; i < 50 && m.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    kill(-m.pid, SIGTERM);
    for (int i = 0; i < 25 && m.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    kill(-m.pid, SIGKILL);  // also catches grandchildren that outlived the server
    if (m.running()) {
        int st = 0;
        waitpid(m.pid, &st, 0);
        m.reaped = true;
    }
    if (m.reader.joinable()) m.reader.join();
    if (m.err_reader.joinable()) m.err_reader.join();
    ::close(m.out_fd);
    ::close(m.err_fd);
}

#endif

bool PipeProcess::write_line(const std::string& line) {
    Impl& m = *impl_;
    if (!alive()) return false;
    { std::lock_guard<std::mutex> lk(m.mu); m.outbox.push_back(line + "\n"); }
    m.out_cv.notify_all();
    return true;
}

PipeProcess::Read PipeProcess::read_line(std::string& out, int timeout_ms) {
    Impl& m = *impl_;
    {
        std::unique_lock<std::mutex> lk(m.mu);
        m.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return !m.lines.empty() || m.eof; });
        if (!m.lines.empty()) {
            out = std::move(m.lines.front());
            m.lines.pop_front();
            return Read::Line;
        }
        if (m.eof) return Read::Closed;
    }
    if (m.running()) return Read::Timeout;
    // The child is gone but something else still holds the pipe: give the last bytes a moment, then report it.
    std::unique_lock<std::mutex> lk(m.mu);
    if (m.cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return !m.lines.empty() || m.eof; }) && !m.lines.empty()) {
        out = std::move(m.lines.front());
        m.lines.pop_front();
        return Read::Line;
    }
    return Read::Closed;
}

bool PipeProcess::alive() {
    Impl& m = *impl_;
    if (!m.started || m.closed) return false;
    { std::lock_guard<std::mutex> lk(m.mu); if (m.eof) return false; }
    return m.running();
}

std::string PipeProcess::stderr_tail() {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->err;
}

}  // namespace vc::platform
