// Built-in tools for macOS and Linux. Same names/schemas as the Windows tools where one exists.
// Everything goes through platform::run_process (argv vectors, no shell) except run_shell, which is confirm-tier.
#ifndef _WIN32
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <initializer_list>
#include <cmath>
#include <ctime>
#include <fstream>
#include <sstream>

#include "platform/process.h"
#include "platform/sysinfo.h"
#include "tools/portable_tools.h"
#include "util.h"

#ifdef __APPLE__
#include <sys/sysctl.h>
#include <sys/time.h>
#endif

namespace vc::tools {
namespace fs = std::filesystem;

namespace {

std::string clip(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

fs::path home_dir() {
    const char* h = std::getenv("HOME");
    return fs::path(h && *h ? h : "/");
}

bool run_ok(const std::vector<std::string>& argv, std::string* out = nullptr, int timeout_ms = 8000, const std::string& in = {}) {
    platform::ProcessOptions o;
    o.timeout_ms = timeout_ms;
    o.max_output = 64 * 1024;
    o.stdin_data = in;
    auto r = platform::run_process(argv, o);
    if (out) *out = r.output;
    return r.started && !r.timed_out && r.exit_code == 0;
}

bool have_command(const std::string& cmd) { return run_ok({"sh", "-c", "command -v \"$0\" >/dev/null 2>&1", cmd}, nullptr, 3000); }

bool open_target(const std::string& target) {
#ifdef __APPLE__
    return run_ok({"open", target});
#else
    return run_ok({"xdg-open", target});
#endif
}

fs::path known_folder(const std::string& name) {
    std::string n = to_lower(name);
    fs::path h = home_dir();
    static const char* known[] = {"documents", "downloads", "desktop", "pictures", "music", "videos"};
    for (auto k : known) {
        if (n == k) {
            std::string dir = k;
            if (n == "videos" && !fs::exists(h / "Videos")) dir = "movies";  // macOS calls it Movies
            dir[0] = (char)std::toupper((unsigned char)dir[0]);
            return h / dir;
        }
    }
    return h;
}

fs::path resolve_folder(const std::string& folder) {
    if (folder.empty()) return known_folder("");
    std::string n = to_lower(folder);
    if (n == "documents" || n == "downloads" || n == "desktop" || n == "pictures" || n == "music" || n == "videos") return known_folder(n);
    fs::path p = folder;
    std::error_code ec;
    return fs::is_directory(p, ec) ? p : known_folder("");
}

std::string read_proc_file(const char* path) {
    std::string s;
    read_text_file(path, s);
    return s;
}

std::string uptime_text() {
    long long up = 0;
#ifdef __APPLE__
    struct timeval bt{};
    size_t len = sizeof(bt);
    if (sysctlbyname("kern.boottime", &bt, &len, nullptr, 0) == 0) up = (long long)std::time(nullptr) - (long long)bt.tv_sec;
#else
    up = (long long)std::atof(read_proc_file("/proc/uptime").c_str());
#endif
    char b[64];
    snprintf(b, sizeof(b), "%lld h %lld min", up / 3600, (up / 60) % 60);
    return b;
}

#ifndef __APPLE__
bool cpu_times(unsigned long long* idle, unsigned long long* total) {
    std::istringstream ss(read_proc_file("/proc/stat"));
    std::string label;
    unsigned long long v[8] = {};
    ss >> label;
    if (label != "cpu") return false;
    for (auto& x : v) ss >> x;
    *idle = v[3] + v[4];
    *total = 0;
    for (auto x : v) *total += x;
    return true;
}
#endif

double used_memory_bytes(uint64_t total) {
#ifdef __APPLE__
    std::string out;
    if (!run_ok({"vm_stat"}, &out)) return 0;
    double page = 4096;
    std::istringstream ss(out);
    std::string line;
    double avail = 0;
    while (std::getline(ss, line)) {
        auto pos = line.find("page size of ");
        if (pos != std::string::npos) page = std::atof(line.c_str() + pos + 13);
        auto val = [&] { return std::atof(line.c_str() + line.find(':') + 1); };
        if (line.rfind("Pages free", 0) == 0 || line.rfind("Pages inactive", 0) == 0 || line.rfind("Pages speculative", 0) == 0)
            avail += val() * page;
    }
    return (double)total - avail;
#else
    std::istringstream ss(read_proc_file("/proc/meminfo"));
    std::string key;
    unsigned long long kb = 0;
    std::string unit;
    double avail = -1;
    while (ss >> key >> kb) {
        std::getline(ss, unit);
        if (key == "MemAvailable:") avail = (double)kb * 1024.0;
    }
    return avail < 0 ? 0 : (double)total - avail;
#endif
}

std::string battery_text() {
#ifdef __APPLE__
    std::string out;
    if (!run_ok({"pmset", "-g", "batt"}, &out)) return "no battery";
    auto p = out.find('%');
    if (p == std::string::npos) return "no battery";
    size_t s = p;
    while (s > 0 && std::isdigit((unsigned char)out[s - 1])) --s;
    std::string r = out.substr(s, p - s + 1);
    if (out.find("AC Power") != std::string::npos) r += " (plugged in)";
    return r;
#else
    std::error_code ec;
    for (auto& e : fs::directory_iterator("/sys/class/power_supply", ec)) {
        std::string name = e.path().filename().string();
        if (name.rfind("BAT", 0) != 0) continue;
        std::string cap = trim(read_proc_file((e.path() / "capacity").string().c_str()));
        std::string st = trim(read_proc_file((e.path() / "status").string().c_str()));
        if (cap.empty()) continue;
        return cap + "%" + (st == "Charging" || st == "Full" ? " (charging/plugged in)" : "");
    }
    return "no battery";
#endif
}

std::string system_stats() {
    auto info = platform::system_info();
    char cpu[96];
#ifdef __APPLE__
    double la[3] = {0, 0, 0};
    getloadavg(la, 3);
    snprintf(cpu, sizeof(cpu), "CPU load average %.2f over %u cores", la[0], info.cpu_count);
#else
    unsigned long long i1 = 0, t1 = 0, i2 = 0, t2 = 0;
    bool ok = cpu_times(&i1, &t1);
    usleep(300 * 1000);
    ok = ok && cpu_times(&i2, &t2) && t2 > t1;
    snprintf(cpu, sizeof(cpu), "CPU %.0f%%", ok ? 100.0 * (1.0 - (double)(i2 - i1) / (double)(t2 - t1)) : 0.0);
#endif
    double total_gb = (double)info.ram_bytes / 1073741824.0;
    double used_gb = used_memory_bytes(info.ram_bytes) / 1073741824.0;
    std::error_code ec;
    auto sp = fs::space("/", ec);
    char buf[512];
    snprintf(buf, sizeof(buf), "%s, memory %.1f of %.1f GB used, / drive %.0f GB free, battery %s, uptime %s", cpu, used_gb, total_gb,
             ec ? 0.0 : (double)sp.available / 1073741824.0, battery_text().c_str(), uptime_text().c_str());
    return buf;
}

std::string get_clipboard() {
    std::string out;
#ifdef __APPLE__
    if (!run_ok({"pbpaste"}, &out)) return "Error: could not read the clipboard";
#else
    bool ok = false;
    if (std::getenv("WAYLAND_DISPLAY") && have_command("wl-paste")) ok = run_ok({"wl-paste", "--no-newline"}, &out);
    else if (have_command("xclip")) ok = run_ok({"xclip", "-selection", "clipboard", "-o"}, &out);
    else if (have_command("xsel")) ok = run_ok({"xsel", "--clipboard", "--output"}, &out);
    else return "Error: no clipboard tool found (install wl-clipboard or xclip)";
    if (!ok) return "The clipboard has no text";
#endif
    return out.empty() ? "The clipboard has no text" : clip(out, 2000);
}

std::string set_clipboard(const std::string& text) {
#ifdef __APPLE__
    return run_ok({"pbcopy"}, nullptr, 8000, text) ? "Copied to the clipboard" : "Error: could not write the clipboard";
#else
    // wl-copy / xclip fork into the background to serve the selection; redirect their streams so our pipe closes.
    std::string tool;
    if (std::getenv("WAYLAND_DISPLAY") && have_command("wl-copy")) tool = "wl-copy";
    else if (have_command("xclip")) tool = "xclip -selection clipboard";
    else if (have_command("xsel")) tool = "xsel --clipboard --input";
    else return "Error: no clipboard tool found (install wl-clipboard or xclip)";
    return run_ok({"sh", "-c", "exec " + tool + " >/dev/null 2>&1"}, nullptr, 8000, text) ? "Copied to the clipboard"
                                                                                           : "Error: could not write the clipboard";
#endif
}

bool valid_app_name(const std::string& n) { return !n.empty() && n[0] != '-' && n.find('\0') == std::string::npos; }

std::string open_app(const std::string& name) {
    if (!valid_app_name(name)) return "Error: invalid app name";
#ifdef __APPLE__
    if (run_ok({"open", "-a", name})) return "Opened " + name;
#else
    std::string lower = to_lower(name);
    std::string slug;
    for (char c : lower) slug += c == ' ' ? '-' : c;
    for (auto& cand : {name, lower, slug})
        if (have_command("gtk-launch") && run_ok({"gtk-launch", cand})) return "Opened " + name;
    // Fall back to an executable on PATH, started detached ($0 carries the name, so it is never parsed as shell code).
    if (slug.find('/') == std::string::npos &&
        run_ok({"sh", "-c", "command -v \"$0\" >/dev/null 2>&1 && { nohup \"$0\" >/dev/null 2>&1 & }", lower}))
        return "Opened " + name;
#endif
    return "Could not find an app named '" + name + "'";
}

}  // namespace

void register_portable_tools(Registry& r) {
    r.add({"open_url", "Open a web address (http/https) in the default browser.",
           schema_object({{"url", prop_string("The URL, e.g. https://example.com or example.com")}}, {"url"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string url = trim(a.value("url", ""));
               if (url.empty()) return "Error: no URL";
               std::string lower = to_lower(url);
               if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
                   if (lower.find("://") != std::string::npos || lower.find(':') < lower.find('.'))
                       return "Error: only http and https links can be opened";
                   url = "https://" + url;
               }
               return open_target(url) ? "Opened " + url : "Error: could not open the link";
           },
           nullptr});

    r.add({"web_search", "Search the web in the default browser.",
           schema_object({{"query", prop_string("What to search for")},
                          {"engine", prop_enum("Search site (default google)", {"google", "bing", "duckduckgo", "youtube"})}},
                         {"query"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string q = trim(a.value("query", ""));
               if (q.empty()) return "Error: empty query";
               std::string e = a.value("engine", "google");
               std::string base = e == "bing" ? "https://www.bing.com/search?q="
                                : e == "duckduckgo" ? "https://duckduckgo.com/?q="
                                : e == "youtube" ? "https://www.youtube.com/results?search_query="
                                                 : "https://www.google.com/search?q=";
               return open_target(base + url_encode(q)) ? "Searched " + e + " for '" + q + "'" : "Error: could not open the browser";
           },
           nullptr});

    r.add({"open_app", "Launch an application by name (e.g. firefox, calculator, spotify, discord, steam).",
           schema_object({{"name", prop_string("Application name")}}, {"name"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) return "Error: no app name given";
               return open_app(name);
           },
           nullptr});

    r.add({"get_system_stats", "Report CPU load, memory use, disk space, battery and uptime.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string { return system_stats(); }, nullptr});

    r.add({"get_clipboard", "Read the text currently on the clipboard.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string { return get_clipboard(); }, nullptr});

    r.add({"set_clipboard", "Put text on the clipboard.", schema_object({{"text", prop_string("Text to copy")}}, {"text"}), Tier::Safe,
           [](const json& a) -> std::string { return set_clipboard(a.value("text", "")); }, nullptr});

    r.add({"search_files", "Find files by (part of) name. Searches Documents/Downloads/Desktop/etc. or a given folder.",
           schema_object({{"query", prop_string("Part of the file name")},
                          {"folder", prop_string("documents, downloads, desktop, pictures, music, videos, or a full folder path; default: user profile")}},
                         {"query"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string q = to_lower(trim(a.value("query", "")));
               if (q.empty()) return "Error: empty query";
               fs::path root = resolve_folder(a.value("folder", ""));
               std::vector<fs::path> hits;
               auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
               std::error_code ec;
               for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                    it != fs::recursive_directory_iterator(); it.increment(ec)) {
                   if (ec) { ec.clear(); continue; }
                   if (std::chrono::steady_clock::now() > deadline || hits.size() >= 15) break;
                   std::string name = to_lower(it->path().filename().string());
                   if (it.depth() > 6 || name == "library" || name == ".cache" || name == "node_modules" || name == ".git") {
                       it.disable_recursion_pending();
                       continue;
                   }
                   if (name.find(q) != std::string::npos) hits.push_back(it->path());
               }
               if (hits.empty()) return "No files matching '" + q + "' under " + root.string();
               std::string out;
               for (auto& h : hits) out += h.string() + "\n";
               return out;
           },
           nullptr});

    r.add({"read_file", "Read the text of a small text file (max ~4000 characters returned).",
           schema_object({{"path", prop_string("Full path of the file")}}, {"path"}), Tier::Moderate,
           [](const json& a) -> std::string {
               fs::path p = a.value("path", "");
               std::error_code ec;
               if (!fs::is_regular_file(p, ec)) return "Error: file not found";
               if (fs::file_size(p, ec) > 2 * 1024 * 1024) return "Error: file is larger than 2 MB";
               std::string data;
               if (!read_text_file(p, data)) return "Error: cannot read the file";
               if (data.find('\0') != std::string::npos) return "Error: this looks like a binary file";
               return clip(data, 4000);
           },
           nullptr});

    r.add({"write_note", "Save a quick note to a text file in Documents/VoiceController Notes.",
           schema_object({{"text", prop_string("The note text")}, {"title", prop_string("Optional short title / file name")}}, {"text"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string text = a.value("text", "");
               if (text.empty()) return "Error: empty note";
               fs::path dir = known_folder("documents") / "VoiceController Notes";
               if (const char* o = std::getenv("VC_NOTES_DIR"); o && *o) dir = o;  // test/sandbox override
               std::error_code ec;
               fs::create_directories(dir, ec);
               std::string title = a.value("title", "");
               std::string safe;
               for (char c : title) if (isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') safe += c;
               std::time_t t = std::time(nullptr);
               std::tm tm{};
               localtime_r(&t, &tm);
               char stamp[64];
               std::strftime(stamp, sizeof(stamp), "%Y-%m-%d", &tm);
               fs::path file = dir / ((safe.empty() ? std::string("Notes ") + stamp : safe) + ".txt");
               std::ofstream f(file, std::ios::app | std::ios::binary);
               if (!f) return "Error: cannot write the note";
               char hm[32];
               std::strftime(hm, sizeof(hm), "[%H:%M] ", &tm);
               f << hm << text << "\n";
               return "Saved note to " + file.string();
           },
           nullptr});

    r.add({"run_shell",
           "Run a shell command (sh -c) and return its output. Use only when no dedicated tool fits. The user must approve it first.",
           schema_object({{"command", prop_string("The shell command")}}, {"command"}), Tier::Confirm,
           [](const json& a) -> std::string {
               std::string cmd = a.value("command", "");
               if (trim(cmd).empty()) return "Error: empty command";
               platform::ProcessOptions o;
               o.timeout_ms = 20000;
               o.max_output = 3000;
               auto res = platform::run_process({"sh", "-c", cmd}, o);
               if (!res.started) return "Error: could not start the shell";
               std::string out = res.output.empty() ? "(no output)" : res.output;
               if (res.timed_out) return "Timed out after 20 s. Partial output:\n" + out;
               return (res.exit_code ? "Exit code " + std::to_string(res.exit_code) + "\n" : "") + out;
           },
           [](const json& a) { return "Run shell command:\n" + clip(a.value("command", ""), 400); },
           nullptr});
}

}  // namespace vc::tools
#else
#include "tools/portable_tools.h"
namespace vc::tools {
void register_portable_tools(Registry&) {}  // Windows registers its own tools in tools/builtin.cpp
}  // namespace vc::tools
#endif
