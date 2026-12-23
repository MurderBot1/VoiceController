#include "agent/providers/model_manager.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <thread>

#include <nlohmann/json.hpp>

#include "net/http.h"
#include "util.h"
#ifndef _WIN32
#include "platform/detached.h"
#include "tools/dev_projects.h"
#endif

namespace vc::ollama_mgr {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::string base(std::string u) {
    while (!u.empty() && u.back() == '/') u.pop_back();
    return u;
}

#ifdef _WIN32
bool find_exe(fs::path* out) {
    wchar_t buf[MAX_PATH];
    if (SearchPathW(nullptr, L"ollama.exe", nullptr, MAX_PATH, buf, nullptr)) { *out = buf; return true; }
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n) {
        fs::path p = fs::path(local) / L"Programs" / L"Ollama" / L"ollama.exe";
        std::error_code ec;
        if (fs::exists(p, ec)) { *out = p; return true; }
    }
    return false;
}

#endif

bool wait_running(const std::string& url, int seconds, const std::atomic<bool>* cancel) {
    for (int i = 0; i < seconds * 2; ++i) {
        if (is_running(url)) return true;
        if (cancel && cancel->load()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return false;
}
}  // namespace

const std::vector<Tier>& tiers() {
    static const std::vector<Tier> t = {
        {"~8B", "qwen3.5:9b", "Fast, snappy everyday commands", 6.6, 8},
        {"~30B", "qwen3:30b", "Balanced - stronger multi-step tool calling (MoE)", 19, 24},
        {"~70B", "llama3.3:70b", "Heavy - workstation-grade reasoning", 43, 48},
        {"~120B", "gpt-oss:120b", "Flagship - maximum local accuracy", 65, 80},
    };
    return t;
}

std::string fit_badge(const Tier& t, const HardwareInfo& hw) {
    double vram = (double)hw.best_vram() / (1024.0 * 1024 * 1024);
    double ram = (double)hw.ram_bytes / (1024.0 * 1024 * 1024);
    if (vram >= t.need_gb) return "Recommended";
    if (ram >= t.need_gb) return "May run slow";
    return "Requires more memory";
}

bool is_running(const std::string& url) {
    HttpRequest r;
    r.url = base(url) + "/api/tags";
    r.timeout_ms = 2500;
    return http_request(r).ok();
}

bool list_installed(const std::string& url, std::vector<LocalModel>* out, std::string* err) {
    HttpRequest r;
    r.url = base(url) + "/api/tags";
    r.timeout_ms = 8000;
    auto resp = http_request(r);
    if (!resp.ok()) { if (err) *err = resp.error.empty() ? "HTTP " + std::to_string(resp.status) : resp.error; return false; }
    json j = json::parse(resp.body, nullptr, false);
    out->clear();
    if (j.is_object() && j.contains("models"))
        for (auto& m : j["models"]) out->push_back({m.value("name", ""), m.value("size", 0ULL)});
    return true;
}

bool is_installed(const std::string& url, const std::string& tag) {
    std::vector<LocalModel> models;
    if (!list_installed(url, &models, nullptr)) return false;
    std::string want = tag.find(':') == std::string::npos ? tag + ":latest" : tag;
    for (auto& m : models) if (m.name == want || m.name == tag) return true;
    return false;
}

bool pull(const std::string& url, const std::string& tag,
          const std::function<void(const std::string&, unsigned long long, unsigned long long)>& progress,
          const std::atomic<bool>* cancel, std::string* err) {
    HttpRequest r;
    r.method = "POST";
    r.url = base(url) + "/api/pull";
    r.body = json{{"model", tag}, {"stream", true}}.dump();
    r.timeout_ms = 300000;
    r.cancel = cancel;
    std::string line_buf, failure;
    bool success = false;
    auto handle_line = [&](const std::string& line) {
        json j = json::parse(line, nullptr, false);
        if (!j.is_object()) return;
        if (j.contains("error")) { failure = j["error"].is_string() ? j["error"].get<std::string>() : "pull failed"; return; }
        std::string status = j.value("status", "");
        if (status == "success") success = true;
        if (progress) progress(status, j.value("completed", 0ULL), j.value("total", 0ULL));
    };
    auto resp = http_request(r, [&](const char* d, size_t n) {
        line_buf.append(d, n);
        size_t pos;
        while ((pos = line_buf.find('\n')) != std::string::npos) {
            handle_line(line_buf.substr(0, pos));
            line_buf.erase(0, pos + 1);
        }
        return failure.empty();
    });
    if (!line_buf.empty()) handle_line(line_buf);
    if (!failure.empty()) { if (err) *err = failure; return false; }
    if (!resp.error.empty()) { if (err) *err = resp.error; return false; }
    if (!resp.ok()) { if (err) *err = "HTTP " + std::to_string(resp.status) + " " + resp.body.substr(0, 200); return false; }
    return success;
}

bool remove(const std::string& url, const std::string& tag, std::string* err) {
    HttpRequest r;
    r.method = "DELETE";
    r.url = base(url) + "/api/delete";
    r.body = json{{"model", tag}}.dump();
    auto resp = http_request(r);
    if (!resp.ok()) { if (err) *err = resp.error.empty() ? "HTTP " + std::to_string(resp.status) : resp.error; return false; }
    return true;
}

bool ensure_ready(const std::string& url, const std::function<void(const std::string&)>& status,
                  const std::atomic<bool>* cancel, std::string* err) {
    auto say = [&](const std::string& s) { if (status) status(s); };
    if (is_running(url)) return true;

#ifndef _WIN32
    // macOS/Linux: we do not auto-install Ollama (package managers / the official script need privileges and a
    // terminal). If the binary exists, start `ollama serve` detached; otherwise explain how to install it.
    std::string exe = dev::find_program("ollama", {});
#ifdef __APPLE__
    // The downloaded app carries its own server and may not have put a command on PATH.
    std::error_code ec;
    if (const char* app = "/Applications/Ollama.app/Contents/Resources/ollama"; exe.empty() && fs::exists(app, ec)) exe = app;
#endif
    if (exe.empty()) {
        if (err) *err = "Ollama is not installed. Install it from https://ollama.com/download and run `ollama serve`.";
        return false;
    }
    say("Starting Ollama...");
    std::string start_error;
    if (!platform::launch_detached({exe, "serve"}, "", start_error)) {
        if (err) *err = start_error;
        return false;
    }
    if (wait_running(url, 30, cancel)) return true;
    if (err) *err = "Ollama is installed but did not start";
    return false;
#else
    fs::path exe;
    auto start_server = [&](const fs::path& p) {
        say("Starting Ollama...");
        std::wstring cmd = L"\"" + p.wstring() + L"\" serve";
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    };

    if (find_exe(&exe)) {
        start_server(exe);
        if (wait_running(url, 30, cancel)) return true;
        if (err) *err = "Ollama is installed but did not start";
        return false;
    }

    // Not installed: download and run the official installer silently.
    say("Downloading the Ollama installer...");
    fs::path setup = app_dir() / L"downloads" / L"OllamaSetup.exe";
    DownloadOptions opt;
    opt.cancel = cancel;
    opt.progress = [&](uint64_t d, uint64_t t) {
        if (t) say("Downloading the Ollama installer... " + std::to_string(d * 100 / t) + "%");
    };
    if (!http_download("https://ollama.com/download/OllamaSetup.exe", setup, opt, err)) return false;
    say("Installing Ollama...");
    std::wstring cmd = L"\"" + setup.wstring() + L"\" /SILENT /SUPPRESSMSGBOXES /NORESTART";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (err) *err = "Could not launch the Ollama installer";
        return false;
    }
    while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) {
        if (cancel && cancel->load()) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); if (err) *err = "cancelled"; return false; }
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    say("Starting Ollama...");
    if (wait_running(url, 25, cancel)) return true;
    if (find_exe(&exe)) {
        start_server(exe);
        if (wait_running(url, 30, cancel)) return true;
    }
    if (err) *err = "Ollama was installed but the server did not start";
    return false;
#endif
}

}  // namespace vc::ollama_mgr
