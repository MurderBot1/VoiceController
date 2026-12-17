#include "util.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>

namespace vc {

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

const std::filesystem::path& app_dir() {
    static std::filesystem::path dir = [] {
        PWSTR p = nullptr;
        std::filesystem::path base;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) base = p;
        CoTaskMemFree(p);
        auto d = base / L"VoiceController";
        std::error_code ec;
        std::filesystem::create_directories(d, ec);
        return d;
    }();
    return dir;
}

std::filesystem::path exe_path() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return std::filesystem::path(std::wstring(buf, n));
}

std::filesystem::path install_exe_path() { return app_dir() / L"VoiceController.exe"; }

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
    auto dir = app_dir() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto file = dir / L"voicecontroller.log";
    if (std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > 1024 * 1024) {
        std::filesystem::rename(file, dir / L"voicecontroller.1.log", ec);
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    char ts[64];
    snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d.%03d ", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::ofstream f(file, std::ios::app | std::ios::binary);
    f << ts << msg << "\r\n";
    OutputDebugStringA((std::string(msg) + "\n").c_str());
}

static HWND g_ui = nullptr;
void set_ui_window(HWND h) { g_ui = h; }
HWND ui_window() { return g_ui; }
void ui_post(std::function<void()> fn) {
    if (!g_ui) return;
    auto* p = new std::function<void()>(std::move(fn));
    if (!PostMessageW(g_ui, WM_VC_RUN, 0, (LPARAM)p)) delete p;
}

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
    tmp += L".tmp";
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
