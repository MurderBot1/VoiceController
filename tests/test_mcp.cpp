// MCP client tests. The fake stdio server is this test binary started with "--fake-mcp <mode>".
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#include "test.h"
#include "tools/mcp.h"
#include "util.h"

using namespace vc;
using nlohmann::json;
namespace fs = std::filesystem;

// Modes: modern | legacy | legacy_silent (ignores server/discover) | legacy_strict (exits on it) | hang | die
static int fake_mcp_server(const char* mode_name) {
    const std::string mode = mode_name;
    if (mode == "die") { std::cerr << "boom: missing API key" << std::endl; return 3; }
    const bool modern = mode == "modern";
    bool initialized = false;
    auto send = [](const json& m) { std::cout << m.dump() << std::endl; };
    std::string line;
    while (std::getline(std::cin, line)) {
        json m = json::parse(line, nullptr, false);
        if (mode == "hang" || !m.is_object() || !m.contains("id") || !m.contains("method")) continue;
        const std::string method = m["method"];
        json id = m["id"];
        json params = m.value("params", json::object());
        auto ok = [&](json result) {
            if (modern) result["resultType"] = "complete";
            send({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
        };
        auto error = [&](int code, const std::string& what) {
            send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", what}}}});
        };
        if (modern && !(params.contains("_meta") && params["_meta"].contains("io.modelcontextprotocol/protocolVersion"))) {
            error(-32602, "missing _meta");
            continue;
        }
        if (method == "server/discover") {
            if (mode == "legacy_silent") continue;
            if (mode == "legacy_strict") return 1;
            if (!modern) { error(-32601, "Method not found"); continue; }
            ok({{"supportedVersions", {"2026-07-28"}}, {"capabilities", {{"tools", json::object()}}}});
        } else if (method == "initialize" && !modern) {
            initialized = true;
            std::cout << "a server logging to stdout" << std::endl;  // noise the client must skip
            ok({{"protocolVersion", "2025-06-18"}, {"capabilities", {{"tools", json::object()}}}, {"serverInfo", {{"name", "fake"}}}});
        } else if (!modern && !initialized) {
            error(-32002, "not initialized");
        } else if (method == "tools/list") {
            json echo = {{"name", "echo"}, {"description", "Echo text back."},
                         {"inputSchema", {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}}}}}};
            if (!params.contains("cursor")) ok({{"tools", {echo}}, {"nextCursor", "page2"}});
            else ok({{"tools", {{{"name", "fake.crash"}, {"inputSchema", {{"type", "object"}}}},
                                {{"name", "env"}, {"inputSchema", {{"type", "object"}}}}}}});
        } else if (method == "tools/call") {
            const std::string name = params.value("name", "");
            if (name == "fake.crash") return 7;
            std::string text = name == "env" ? std::string(std::getenv("FAKE_MCP_VAR") ? std::getenv("FAKE_MCP_VAR") : "(unset)")
                                             : "echo: " + params["arguments"].value("text", "");
            ok({{"content", {{{"type", "text"}, {"text", text}}}}});
        } else {
            error(-32601, "Method not found");
        }
    }
    return 0;
}

static const bool fake_registered = (vctest::fake_server() = &fake_mcp_server) != nullptr;

namespace {

mcp::ServerConfig fake(const std::string& mode) {
    mcp::ServerConfig c;
    c.name = "fake";
    c.command = narrow(exe_path().wstring());
    c.args = {"--fake-mcp", mode};
    c.startup_timeout_ms = 20000;
    c.probe_timeout_ms = 1500;
    return c;
}

json server_entry(const std::string& mode) {
    return {{"command", narrow(exe_path().wstring())}, {"args", {"--fake-mcp", mode}}};
}

struct TempConfig {
    fs::path file;
    explicit TempConfig(const json& servers) {
        file = fs::temp_directory_path() / ("vc_mcp_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        write(servers);
        mcp::set_config_path_for_tests(file);
    }
    void write(const json& servers) { write_text_file(file, json{{"mcpServers", servers}}.dump()); }
    ~TempConfig() {
        mcp::set_config_path_for_tests({});
        std::error_code ec;
        fs::remove(file, ec);
    }
};

void talk(const std::string& mode, const std::string& version) {
    mcp::Client c(fake(mode));
    std::string err;
    bool ok = c.connect(&err);
    CHECK(ok);
    if (!ok) { std::printf("  connect(%s): %s\n", mode.c_str(), err.c_str()); return; }
    CHECK(c.protocol_version() == version);
    CHECK(c.tools().size() == 3);  // two pages
    CHECK(c.call("echo", {{"text", "hi there"}}) == "echo: hi there");
    c.close();
    CHECK(!c.alive());
}

}  // namespace

TEST(mcp_stdio_modern_and_legacy_servers) {
    talk("modern", "2026-07-28");
    talk("legacy", "2025-06-18");
    talk("legacy_silent", "2025-06-18");  // probe times out, initialize is sent as well
    talk("legacy_strict", "2025-06-18");  // exits on the probe, restarted without it
}

TEST(mcp_stdio_failures_are_reported) {
    std::string err;
    mcp::Client dead(fake("die"));
    CHECK(!dead.connect(&err));
    CHECK(err.find("missing API key") != std::string::npos);

    auto cfg = fake("hang");
    cfg.startup_timeout_ms = 1000;
    cfg.probe_timeout_ms = 300;
    mcp::Client hung(cfg);
    CHECK(!hung.connect(&err));
    CHECK(err.find("timed out") != std::string::npos);

    cfg = fake("modern");
    cfg.command = "vc-no-such-program";
    mcp::Client missing(cfg);
    CHECK(!missing.connect(&err));
    CHECK(err.find("vc-no-such-program") != std::string::npos);
}

TEST(mcp_manager_registers_tools_without_blocking) {
    json modern = server_entry("modern");
    modern["env"] = {{"FAKE_MCP_VAR", "from-config"}};
    json legacy = server_entry("legacy");
    legacy["tier"] = "safe";
    json hang = server_entry("hang");
    json off = server_entry("modern");
    off["disabled"] = true;
    TempConfig cfg({{"one", modern}, {"two", legacy}, {"slow", hang}, {"off", off}});

    tools::Registry reg;
    reg.add({"builtin_thing", "x", tools::schema_object({}), tools::Tier::Safe, [](const json&) { return std::string(); }});
    {
        mcp::Manager m(reg);
        auto t0 = std::chrono::steady_clock::now();
        m.reload();
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));  // the hung server does not block
        for (int i = 0; i < 400 && reg.size() < 7; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(reg.size() == 7);
        CHECK(!m.wait_settled(10));  // "slow" is still connecting

        const tools::Tool* echo = reg.find("mcp__one__echo");
        const tools::Tool* env = reg.find("mcp__one__env");
        const tools::Tool* safe = reg.find("mcp__two__echo");
        CHECK(echo && env && safe && reg.find("mcp__one__fake_crash"));
        if (echo && env && safe) {
            CHECK(echo->source == "mcp");
            CHECK(echo->tier == tools::Tier::Confirm);
            CHECK(safe->tier == tools::Tier::Safe);
            CHECK(echo->describe({{"text", "abc"}}).find("abc") != std::string::npos);
            std::string out = echo->run({{"text", "yo"}});
            CHECK(out.find("untrusted data") != std::string::npos);
            CHECK(out.find("echo: yo") != std::string::npos);
            CHECK(env->run(json::object()).find("from-config") != std::string::npos);

            // A crash fails that call; the next one restarts the server.
            CHECK(reg.find("mcp__one__fake_crash")->run(json::object()).find("Error:") != std::string::npos);
            CHECK(echo->run({{"text", "again"}}).find("echo: again") != std::string::npos);
        }
        CHECK(mcp::snapshot().servers.size() == 4);
        CHECK(mcp::snapshot().tools.size() == 6);

        // Reload: a removed server takes its tools with it.
        cfg.write({{"two", legacy}});
        m.reload();
        CHECK(m.wait_settled(10000));
        CHECK(reg.size() == 4);
        CHECK(!reg.find("mcp__one__echo"));
        CHECK(reg.find("mcp__two__echo"));
    }
    CHECK(reg.size() == 1);  // stopping removes every MCP tool
    CHECK(mcp::snapshot().servers.empty());
}

TEST(mcp_config_parsing) {
    std::vector<std::string> errors;
    auto list = mcp::parse_config(json::parse(R"({"mcpServers":{
        "files": {"command":"npx","args":["-y","pkg","C:\\dir"],"env":{"K":"v"},"tier":"moderate"},
        "web": {"url":"https://example.com/mcp","headers":{"Authorization":"Bearer t"},"timeoutMs":5000},
        "both": {"command":"a","url":"https://x"}, "none": {}, "sse": {"type":"sse","url":"https://x"},
        "tier": {"command":"a","tier":"root"}, "types": {"command":5}, "inject": {"url":"https://x","headers":{"A":"b\r\nC: d"}}
    }})"), &errors);
    CHECK(list.size() == 2);
    CHECK(errors.size() == 6);
    if (list.size() == 2) {
        CHECK(list[0].name == "files" && list[0].args.size() == 3 && list[0].tier == "moderate" && list[0].env.size() == 1);
        CHECK(list[1].url == "https://example.com/mcp" && list[1].tier == "confirm" && list[1].timeout_ms == 5000);
    }
    errors.clear();
    CHECK(mcp::parse_config(json::array(), &errors).empty() && errors.size() == 1);
}

TEST(mcp_names_headers_results_and_sse) {
    CHECK(mcp::tool_name("my server", "admin.tools.list") == "mcp__my_server__admin_tools_list");
    std::string a = mcp::tool_name("srv", std::string(80, 'a') + "1"), b = mcp::tool_name("srv", std::string(80, 'a') + "2");
    CHECK(a.size() == 64 && b.size() == 64 && a != b);

    CHECK(mcp::base64("Hello") == "SGVsbG8=");
    CHECK(mcp::header_value("us-west1") == "us-west1");
    CHECK(mcp::header_value(" padded ") == "=?base64?IHBhZGRlZCA=?=");
    CHECK(mcp::header_value("a\r\nb").rfind("=?base64?", 0) == 0);

    std::vector<std::pair<std::string, std::vector<std::string>>> h;
    std::string why;
    CHECK(mcp::header_annotations(json::parse(R"({"properties":{"o":{"type":"object","properties":{"r":{"type":"string","x-mcp-header":"Region"}}}}})"), &h, &why));
    CHECK(h.size() == 1 && h[0].second.size() == 2);
    CHECK(!mcp::header_annotations(json::parse(R"({"properties":{"l":{"type":"array","items":{"type":"string","x-mcp-header":"X"}}}})"), &h, &why));
    CHECK(!mcp::header_annotations(json::parse(R"({"properties":{"n":{"type":"number","x-mcp-header":"X"}}})"), &h, &why));

    CHECK(mcp::result_text(json::parse(R"({"content":[{"type":"text","text":"a"},{"type":"image","mimeType":"image/png","data":"x"}]})")) ==
          "a\n[image (image/png) not shown]");
    CHECK(mcp::result_text(json::parse(R"({"content":[],"structuredContent":{"n":1}})")) == "{\"n\":1}");
    CHECK(mcp::result_text(json::parse(R"({"content":[{"type":"text","text":"bad date"}],"isError":true})")) ==
          "Error reported by the tool: bad date");

    mcp::SseParser p;
    std::vector<std::string> events;
    auto collect = [&](const std::string& d) { events.push_back(d); return true; };
    const std::string s = ": keep-alive\r\n\r\nevent: message\r\ndata: {\"a\":\r\ndata: 1}\r\n\r\ndata:x";
    for (char c : s) p.feed(&c, 1, collect);
    p.finish(collect);
    CHECK(events.size() == 2 && events[0] == "{\"a\":\n1}" && events[1] == "x");
}

namespace {

std::string header(const HttpRequest& q, const std::string& name) {
    for (auto& [k, v] : q.headers)
        if (to_lower(k) == to_lower(name)) return v;
    return "";
}

HttpResponse reply(int status, const std::string& body, const DataCallback& on_data, bool sse = false) {
    HttpResponse r;
    r.status = status;
    std::string text = sse ? "event: message\ndata: " + body + "\n\n" : body;
    if (on_data && r.ok()) on_data(text.data(), text.size());
    else r.body = text;
    return r;
}

}  // namespace

TEST(mcp_http_modern) {
    std::vector<HttpRequest> seen;
    mcp::HttpFn http = [&](const HttpRequest& q, const DataCallback& on_data) {
        seen.push_back(q);
        json m = json::parse(q.body);
        json res = {{"resultType", "complete"}};
        const std::string method = m["method"];
        if (method == "server/discover") {
            res["supportedVersions"] = {"2026-07-28"};
            res["capabilities"] = {{"tools", json::object()}};
        } else if (method == "tools/list") {
            res["tools"] = json::parse(R"([
              {"name":"sql","inputSchema":{"type":"object","properties":{"region":{"type":"string","x-mcp-header":"Region"}}}},
              {"name":"broken","inputSchema":{"type":"object","properties":{"n":{"type":"number","x-mcp-header":"N"}}}}])");
        } else {
            res["content"] = {{{"type", "text"}, {"text", "rows"}}};
        }
        return reply(200, json{{"jsonrpc", "2.0"}, {"id", m["id"]}, {"result", res}}.dump(), on_data, method == "tools/call");
    };
    mcp::ServerConfig cfg;
    cfg.name = "web";
    cfg.url = "https://example.invalid/mcp";
    cfg.headers = {{"Authorization", "Bearer k"}};
    mcp::Client c(cfg, nullptr, http);
    std::string err;
    CHECK(c.connect(&err));
    CHECK(c.tools().size() == 1);  // the invalid x-mcp-header tool is left out
    CHECK(c.call("sql", {{"region", "us-west1"}}) == "rows");
    CHECK(seen.size() == 3);
    if (seen.size() == 3) {
        CHECK(header(seen[2], "MCP-Protocol-Version") == "2026-07-28");
        CHECK(header(seen[2], "Mcp-Method") == "tools/call");
        CHECK(header(seen[2], "Mcp-Name") == "sql");
        CHECK(header(seen[2], "Mcp-Param-Region") == "us-west1");
        CHECK(header(seen[2], "Authorization") == "Bearer k");
        CHECK(json::parse(seen[2].body)["params"]["_meta"].contains("io.modelcontextprotocol/clientCapabilities"));
    }
}

TEST(mcp_http_legacy_session) {
    int sessions = 0, deletes = 0;
    bool expire = false;
    mcp::HttpFn http = [&](const HttpRequest& q, const DataCallback& on_data) {
        if (q.method == "DELETE") { ++deletes; return reply(200, "", on_data); }
        json m = json::parse(q.body);
        const std::string method = m["method"];
        if (method == "server/discover") return reply(400, "Bad Request: Server not initialized", on_data);
        if (method == "initialize") {
            json res = {{"protocolVersion", "2025-11-25"}, {"capabilities", {{"tools", json::object()}}}};
            HttpResponse r = reply(200, json{{"jsonrpc", "2.0"}, {"id", m["id"]}, {"result", res}}.dump(), on_data, true);
            r.headers = {{"Mcp-Session-Id", "s" + std::to_string(++sessions)}};
            return r;
        }
        if (header(q, "Mcp-Session-Id") != "s" + std::to_string(sessions) || (expire && method == "tools/call")) {
            expire = false;
            return reply(404, "", on_data);
        }
        if (!m.contains("id")) return reply(202, "", on_data);
        json res = method == "tools/list" ? json{{"tools", {{{"name", "t"}, {"inputSchema", {{"type", "object"}}}}}}}
                                          : json{{"content", {{{"type", "text"}, {"text", "done"}}}}};
        return reply(200, json{{"jsonrpc", "2.0"}, {"id", m["id"]}, {"result", res}}.dump(), on_data);
    };
    mcp::ServerConfig cfg;
    cfg.name = "old";
    cfg.url = "https://example.invalid/mcp";
    mcp::Client c(cfg, nullptr, http);
    std::string err;
    CHECK(c.connect(&err));
    CHECK(c.protocol_version() == "2025-11-25");
    CHECK(c.call("t", json::object()) == "done");
    expire = true;
    CHECK(c.call("t", json::object()) == "done");  // new session, then the call again
    CHECK(sessions == 2);
    c.close();
    CHECK(deletes == 1);
}
