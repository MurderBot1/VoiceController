#include "platform/detached.h"

#ifdef _WIN32
#include <windows.h>

#include "util.h"
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace vc::platform {

#ifdef _WIN32
bool launch_detached(const std::vector<std::string>& argv, const std::string& working_dir, std::string& error) {
    if (argv.empty()) { error = "empty command"; return false; }
    std::string low = to_lower(argv[0]);
    bool batch = low.size() > 4 && (low.ends_with(".cmd") || low.ends_with(".bat"));
    std::wstring cmd;
    for (auto& a : argv) {
        // cmd.exe re-reads a batch file's command line, so nothing it treats specially may be in it.
        if (a.find('"') != std::string::npos || (batch && a.find_first_of("%!^&|<>") != std::string::npos)) {
            error = "the command or folder name has characters that cannot be passed safely";
            return false;
        }
        std::wstring w = widen(a);
        if (!w.empty() && w.back() == L'\\') w += L'\\';  // a trailing backslash must not escape the quote
        if (!cmd.empty()) cmd += L' ';
        cmd += L'"' + w + L'"';
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cwd = widen(working_dir);
    if (!CreateProcessW(widen(argv[0]).c_str(), cmd.data(), nullptr, nullptr, FALSE, batch ? CREATE_NO_WINDOW : 0, nullptr,
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
        error = "could not start '" + argv[0] + "' (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#else
bool launch_detached(const std::vector<std::string>& argv, const std::string& working_dir, std::string& error) {
    if (argv.empty()) { error = "empty command"; return false; }
    std::vector<char*> args;
    for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    int fds[2];
    if (pipe(fds) != 0) { error = "pipe failed"; return false; }
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);  // a successful exec closes it
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); error = "fork failed"; return false; }
    if (pid == 0) {
        close(fds[0]);
        setsid();
        if (fork() != 0) _exit(0);  // the grandchild is adopted by init, so no zombie is left behind
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        if (working_dir.empty() || chdir(working_dir.c_str()) == 0) execv(args[0], args.data());
        int e = errno;
        (void)!write(fds[1], &e, sizeof(e));
        _exit(127);
    }
    close(fds[1]);
    int e = 0;
    ssize_t n;
    do { n = read(fds[0], &e, sizeof(e)); } while (n < 0 && errno == EINTR);
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (n > 0) { error = "could not start '" + argv[0] + "': " + strerror(e); return false; }
    return true;
}
#endif

}  // namespace vc::platform
