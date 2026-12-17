// macOS/Linux only: portable tools, config round trip, and the libcurl HTTP client against a loopback server.
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

#include "app/config.h"
#include "app/secrets.h"
#include "net/hash.h"
#include "net/http.h"
#include "test.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
namespace fs = std::filesystem;
using vc::tools::json;

namespace {

// Point the data dir at a scratch folder before anything calls app_dir() (it is cached on first use), so tests never
// touch the real user profile/keychain data.
struct DataDirSandbox {
    DataDirSandbox() {
        auto d = fs::temp_directory_path() / ("vc_test_data_" + std::to_string((long)getpid()));
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d, ec);
        setenv("VC_DATA_DIR", d.string().c_str(), 1);
        setenv("VC_NOTES_DIR", (d / "notes").string().c_str(), 1);
    }
} g_sandbox;

tools::Registry& reg() {
    static tools::Registry r = [] { tools::Registry x; tools::register_builtin_tools(x); return x; }();
    return r;
}

std::string run(const char* tool, const json& args) {
    auto* t = reg().find(tool);
    return t ? t->run(args) : "MISSING TOOL";
}

// One-shot loopback HTTP server: serves `connections` requests with a handler, then exits.
struct MiniServer {
    int fd = -1;
    int port = 0;
    std::thread th;
    std::vector<std::string> requests;  // reserved up front so reads from the test thread never see a reallocation
    MiniServer(int connections, std::function<std::string(const std::string&)> handler) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        bind(fd, (sockaddr*)&a, sizeof(a));
        socklen_t len = sizeof(a);
        getsockname(fd, (sockaddr*)&a, &len);
        port = ntohs(a.sin_port);
        listen(fd, 8);
        requests.reserve(16);
        th = std::thread([this, connections, handler] {
            for (int i = 0; i < connections; ++i) {
                pollfd p{fd, POLLIN, 0};
                if (poll(&p, 1, 8000) <= 0) break;
                int c = accept(fd, nullptr, nullptr);
                if (c < 0) break;
                std::string req;
                char buf[4096];
                size_t need = std::string::npos;
                while (true) {
                    pollfd cp{c, POLLIN, 0};
                    if (poll(&cp, 1, 3000) <= 0) break;
                    ssize_t n = read(c, buf, sizeof(buf));
                    if (n <= 0) break;
                    req.append(buf, (size_t)n);
                    auto he = req.find("\r\n\r\n");
                    if (he == std::string::npos) continue;
                    if (need == std::string::npos) {
                        need = he + 4;
                        auto cl = req.find("Content-Length: ");
                        if (cl == std::string::npos) cl = req.find("content-length: ");
                        if (cl != std::string::npos && cl < he) need += (size_t)atoll(req.c_str() + cl + 16);
                    }
                    if (req.size() >= need) break;
                }
                requests.push_back(req);
                std::string resp = handler(req);
                size_t off = 0;
                while (off < resp.size()) {
                    ssize_t w = write(c, resp.data() + off, resp.size() - off);
                    if (w <= 0) break;
                    off += (size_t)w;
                }
                close(c);
            }
        });
    }
    ~MiniServer() { th.join(); close(fd); }
    std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(port) + path; }
};

std::string reply(int code, const std::string& body, const std::string& extra = "") {
    return "HTTP/1.1 " + std::to_string(code) + " X\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\nConnection: close\r\n" + extra + "\r\n" + body;
}

}  // namespace

TEST(portable_tools_registered_with_valid_schemas) {
    const char* names[] = {"open_url", "web_search", "open_app", "get_system_stats", "get_clipboard", "set_clipboard",
                           "read_file", "search_files", "write_note", "run_shell", "create_skill"};
    for (auto n : names) {
        auto* t = reg().find(n);
        CHECK(t != nullptr);
        if (!t) continue;
        CHECK(t->parameters["type"] == "object" && t->parameters.contains("properties"));
        CHECK(!t->description.empty() && t->run);
    }
    CHECK(reg().find("run_shell")->tier == tools::Tier::Confirm);
    CHECK(reg().find("run_powershell") == nullptr);
}

TEST(portable_open_url_rejects_non_http) {
    CHECK(run("open_url", {{"url", "file:///etc/passwd"}}).find("only http") != std::string::npos);
    CHECK(run("open_url", {{"url", "javascript:alert(1)"}}).find("only http") != std::string::npos);
    CHECK(run("open_url", {{"url", ""}}).find("Error") == 0);
    CHECK(run("open_app", {{"name", "-rf"}}).find("Error") == 0);
}

TEST(portable_file_tools_roundtrip) {
    fs::path dir = fs::temp_directory_path() / "vc_test_portable_files";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    fs::path f = dir / "unit_test_note_xyz.txt";
    { std::ofstream o(f); o << "hello from the unit test"; }
    CHECK(run("search_files", {{"query", "note_xyz"}, {"folder", dir.string()}}).find("unit_test_note_xyz.txt") != std::string::npos);
    CHECK(run("read_file", {{"path", f.string()}}) == "hello from the unit test");
    CHECK(run("read_file", {{"path", (dir / "missing.txt").string()}}).find("not found") != std::string::npos);
    { std::ofstream o(dir / "bin.dat", std::ios::binary); o.put('a'); o.put('\0'); o.put('b'); }
    CHECK(run("read_file", {{"path", (dir / "bin.dat").string()}}).find("binary") != std::string::npos);
    auto saved = run("write_note", {{"text", "buy milk"}, {"title", "shopping"}});
    CHECK(saved.find("Saved note to") == 0);
    std::string note;
    CHECK(read_text_file(fs::path(getenv("VC_NOTES_DIR")) / "shopping.txt", note) && note.find("buy milk") != std::string::npos);
    fs::remove_all(dir, ec);
}

TEST(portable_system_stats_and_shell) {
    CHECK(run("get_system_stats", json::object()).find("memory") != std::string::npos);
    CHECK(run("run_shell", {{"command", "echo hello-vc"}}).find("hello-vc") != std::string::npos);
    CHECK(run("run_shell", {{"command", "exit 3"}}).find("Exit code 3") == 0);
    CHECK(run("run_shell", {{"command", "  "}}).find("Error") == 0);
}

TEST(portable_config_roundtrip_and_defaults) {
    Config c;
    c.provider = "openai";
    c.model = "gpt-test";
    c.base_url = "http://127.0.0.1:1/v1";
    c.max_tool_steps = 7;
    CHECK(c.save());
    CHECK(fs::exists(app_dir() / "config.json"));
    Config d = Config::load();
    CHECK(d.provider == "openai" && d.model == "gpt-test" && d.base_url == c.base_url && d.max_tool_steps == 7);
}

TEST(portable_secrets_roundtrip_in_sandbox) {
    CHECK(secrets::set_key("vc-portable-test", "sk-abc"));
    CHECK(secrets::get_key("vc-portable-test") == "sk-abc");
    secrets::remove_key("vc-portable-test");
    CHECK(!secrets::has_key("vc-portable-test"));
}

TEST(http_get_post_and_error_body) {
    MiniServer srv(3, [](const std::string& req) {
        if (req.rfind("GET /ok", 0) == 0) return reply(200, "hello");
        if (req.rfind("POST /echo", 0) == 0) return reply(200, req.substr(req.find("\r\n\r\n") + 4));
        return reply(404, "{\"error\":\"nope\"}");
    });
    auto r = http_request({"GET", srv.url("/ok"), {}, "", 5000, nullptr});
    CHECK(r.ok() && r.body == "hello" && r.error.empty());
    HttpRequest p;
    p.method = "POST";
    p.url = srv.url("/echo");
    p.headers = {{"X-Test", "1"}};
    p.body = "{\"a\":1}";
    auto r2 = http_request(p);
    CHECK(r2.ok() && r2.body == "{\"a\":1}");
    CHECK(srv.requests.size() >= 2 && srv.requests[1].find("X-Test: 1") != std::string::npos);
    CHECK(srv.requests[1].find("Content-Type: application/json") != std::string::npos);
    CHECK(srv.requests[1].find("User-Agent: VoiceController/") != std::string::npos);
    auto r3 = http_request({"GET", srv.url("/missing"), {}, "", 5000, nullptr});
    CHECK(r3.status == 404 && !r3.ok() && r3.body.find("nope") != std::string::npos);
}

TEST(http_streaming_and_abort) {
    MiniServer srv(2, [](const std::string&) { return reply(200, std::string(50000, 'x')); });
    size_t total = 0;
    auto r = http_request({"GET", srv.url("/"), {}, "", 5000, nullptr}, [&](const char*, size_t n) { total += n; return true; });
    CHECK(r.status == 200 && total == 50000 && r.body.empty());
    auto r2 = http_request({"GET", srv.url("/"), {}, "", 5000, nullptr}, [&](const char*, size_t) { return false; });
    CHECK(r2.error == "cancelled");
}

TEST(http_connection_refused_reports_error) {
    int port;
    { MiniServer srv(0, [](const std::string&) { return std::string(); }); port = srv.port; }
    auto r = http_request({"GET", "http://127.0.0.1:" + std::to_string(port) + "/", {}, "", 3000, nullptr});
    CHECK(r.status == 0 && !r.error.empty());
}

TEST(http_download_with_hash) {
    std::string payload;
    for (int i = 0; i < 70000; ++i) payload += (char)('a' + i % 23);
    MiniServer srv(1, [&](const std::string&) { return reply(200, payload); });
    fs::path dest = fs::temp_directory_path() / "vc_test_dl" / "file.bin";
    std::error_code ec;
    fs::remove_all(dest.parent_path(), ec);
    uint64_t last = 0;
    DownloadOptions opt;
    opt.progress = [&](uint64_t done, uint64_t) { last = done; };
    std::string err;
    CHECK(http_download(srv.url("/f"), dest, opt, &err));
    CHECK(err.empty() && last == payload.size());
    CHECK(sha256_file(dest) == sha256_bytes(payload));
    CHECK(!fs::exists(fs::path(dest.string() + ".part")));
    fs::remove_all(dest.parent_path(), ec);
}
#endif
