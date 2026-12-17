#include "util.h"

#ifdef _WIN32
#include <shlobj.h>
#include <cstdlib>
#else
#include <unistd.h>
#include <climits>
#include <cstdlib>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <chrono>

namespace vc {

#ifdef _WIN32
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

#else
// UTF-8 <-> UTF-32 (wchar_t is 32-bit on macOS/Linux). Invalid sequences become U+FFFD.
std::wstring widen(const std::string& s) {
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > s.size()) { w += L'\uFFFD'; ++i; continue; }
        unsigned cp = len == 1 ? c : c & (0xFF >> (len + 1));
        bool bad = false;
        for (int k = 1; k < len; ++k) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) { bad = true; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (bad) { w += L'\uFFFD'; ++i; continue; }
        w += (wchar_t)cp;
        i += len;
    }
    return w;
}

std::string narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t wc : w) {
        unsigned cp = (unsigned)wc;
        if (cp < 0x80) s += (char)cp;
        else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
        else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    }
    return s;
}
#endif

std::filesystem::path app_dir_for(HostOs os, const std::string& home, const std::string& xdg_data_home,
                                  const std::string& local_app_data) {
    switch (os) {
    case HostOs::Windows: return std::filesystem::path(local_app_data) / "VoiceController";
    case HostOs::MacOS: return std::filesystem::path(home) / "Library" / "Application Support" / "VoiceController";
    case HostOs::Linux:
    default:
        if (!xdg_data_home.empty()) return std::filesystem::path(xdg_data_home) / "VoiceController";
        return std::filesystem::path(home) / ".local" / "share" / "VoiceController";
    }
}

const std::filesystem::path& app_dir() {
    static std::filesystem::path dir = [] {
        std::filesystem::path d;
#ifdef _WIN32
        const char* vc_data_dir = std::getenv("VC_DATA_DIR");
        if (vc_data_dir && *vc_data_dir) {
            d = std::filesystem::path(widen(vc_data_dir));
        } else {
            PWSTR p = nullptr;
            std::filesystem::path base;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) base = p;
            CoTaskMemFree(p);
            d = base / L"VoiceController";
        }
#else
        auto env = [](const char* k) { const char* v = std::getenv(k); return std::string(v ? v : ""); };
        if (!env("VC_DATA_DIR").empty()) {
            d = env("VC_DATA_DIR");
        } else {
#ifdef __APPLE__
            d = app_dir_for(HostOs::MacOS, env("HOME"), "", "");
#else
            d = app_dir_for(HostOs::Linux, env("HOME"), env("XDG_DATA_HOME"), "");
#endif
        }
#endif
        std::error_code ec;
        std::filesystem::create_directories(d, ec);
        return d;
    }();
    return dir;
}

std::filesystem::path exe_path() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return std::filesystem::path(std::wstring(buf, n));
#elif defined(__APPLE__)
    char buf[PATH_MAX];
    uint32_t n = sizeof(buf);
    if (_NSGetExecutablePath(buf, &n) != 0) return {};
    std::error_code ec;
    auto p = std::filesystem::weakly_canonical(buf, ec);
    return ec ? std::filesystem::path(buf) : p;
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    return n > 0 ? std::filesystem::path(std::string(buf, (size_t)n)) : std::filesystem::path();
#endif
}

#ifdef _WIN32
std::filesystem::path install_exe_path() { return app_dir() / L"VoiceController.exe"; }
#else
std::filesystem::path install_exe_path() { return app_dir() / "voicecontroller_cli"; }
#endif

bool running_from_install_dir() {
    std::error_code ec;
    return std::filesystem::equivalent(exe_path(), install_exe_path(), ec) && !ec;
}

static std::mutex g_log_mu;

void log(const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    std::lock_guard<std::mutex> lk(g_log_mu);
    auto dir = app_dir() / "logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto file = dir / "voicecontroller.log";
    if (std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > 1024 * 1024) {
        std::filesystem::rename(file, dir / "voicecontroller.1.log", ec);
    }
    char ts[64];
#ifdef _WIN32
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d.%03d ", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
#else
    {
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
        localtime_r(&t, &tm);
        int ms = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
        snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d.%03d ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
    }
#endif
    std::ofstream f(file, std::ios::app | std::ios::binary);
    f << ts << msg << "\r\n";
#ifdef _WIN32
    OutputDebugStringA((std::string(msg) + "\n").c_str());
#endif
}

#ifdef _WIN32
static HWND g_ui = nullptr;
void set_ui_window(HWND h) { g_ui = h; }
HWND ui_window() { return g_ui; }
void ui_post(std::function<void()> fn) {
    if (!g_ui) return;
    auto* p = new std::function<void()>(std::move(fn));
    if (!PostMessageW(g_ui, WM_VC_RUN, 0, (LPARAM)p)) delete p;
}
#endif

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string url_encode(const std::string& s) {
    static const char* hexd = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { o += '%'; o += hexd[c >> 4]; o += hexd[c & 15]; }
    }
    return o;
}

std::string hex(const unsigned char* d, size_t n) {
    static const char* hexd = "0123456789abcdef";
    std::string o;
    for (size_t i = 0; i < n; ++i) { o += hexd[d[i] >> 4]; o += hexd[d[i] & 15]; }
    return o;
}

bool read_text_file(const std::filesystem::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool write_text_file(const std::filesystem::path& p, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    auto tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << data;
        if (!f) return false;
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
        std::filesystem::remove(p, ec);
        std::filesystem::rename(tmp, p, ec);
    }
    return !ec;
}

int compare_versions(const std::string& a, const std::string& b) {
    auto parse = [](std::string s) {
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
        auto dash = s.find_first_of("-+");
        if (dash != std::string::npos) s.erase(dash);
        int v[3] = {0, 0, 0};
        std::stringstream ss(s);
        std::string part;
        for (int i = 0; i < 3 && std::getline(ss, part, '.'); ++i) v[i] = atoi(part.c_str());
        return std::vector<int>(v, v + 3);
    };
    auto x = parse(a), y = parse(b);
    for (int i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

}  // namespace vc
