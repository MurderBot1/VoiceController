#include "tools/mcp_client.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>

#include "platform/pipe_process.h"
#include "util.h"
#include "version.h"

namespace vc::mcp {

using nlohmann::json;

namespace {

const char* const kModern = "2026-07-28";
const char* const kLegacy = "2025-11-25";  // offered in initialize; older servers answer with their own version
const std::set<std::string> kLegacyVersions = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr int kHeaderMismatch = -32020, kMissingCapability = -32021, kUnsupportedVersion = -32022;
constexpr size_t kMaxTools = 128, kMaxPages = 20, kMaxBody = 8 * 1024 * 1024, kMaxResult = 3800;

using Clock = std::chrono::steady_clock;
Clock::time_point after(int ms) { return Clock::now() + std::chrono::milliseconds(ms); }
int remaining(Clock::time_point d) {
    auto n = std::chrono::duration_cast<std::chrono::milliseconds>(d - Clock::now()).count();
    return (int)std::max<long long>(n, 0);
}

// Server text is untrusted: keep it on one line and short when it ends up in a status message.
std::string brief(const std::string& s, size_t n = 300) {
    std::string o;
    for (char c : s) o += (unsigned char)c < 0x20 ? ' ' : c;
    o = trim(o);
    if (o.size() > n) {
        size_t k = n;
        while (k > 0 && (static_cast<unsigned char>(o[k]) & 0xC0) == 0x80) --k;
        o = o.substr(0, k) + "...";
    }
    return o;
}

std::string str(const json& o, const char* key) {
    if (!o.is_object()) return "";
    auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// One JSON-RPC exchange: either a result, a JSON-RPC error from the server, or a local failure.
struct Reply {
    bool ok = false;
    json result;
    bool rpc_error = false;
    int code = 0;
    json data;
    int http_status = 0;
    std::string error;
    bool closed = false;  // stdio: the process is gone
};

bool matches(const json& msg, int id) {
    return msg.is_object() && !msg.contains("method") && msg.contains("id") && msg["id"].is_number_integer() &&
           msg["id"].get<long long>() == id && (msg.contains("result") || msg.contains("error"));
}

Reply reply_from(const json& msg) {
    Reply r;
    if (msg.contains("error")) {
        const json& e = msg["error"];
        r.rpc_error = true;
        r.code = e.is_object() && e.contains("code") && e["code"].is_number_integer() ? e["code"].get<int>() : 0;
        r.data = e.is_object() && e.contains("data") ? e["data"] : json();
        r.error = "server error " + std::to_string(r.code) + ": " + brief(str(e, "message"));
    } else {
        r.ok = true;
        r.result = msg["result"];
    }
    return r;
}

json client_info() { return {{"name", "VoiceController"}, {"version", VC_VERSION_STRING}}; }

}  // namespace

// ---------------------------------------------------------------- helpers

bool SseParser::line(const std::function<bool(const std::string&)>& on_event) {
    std::string l;
    l.swap(line_);
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (l.empty()) {  // blank line: dispatch
        if (!has_data_) return true;
        std::string d;
        d.swap(data_);
        has_data_ = false;
        return on_event(d);
    }
    if (l.compare(0, 5, "data:") == 0) {
        size_t start = l.size() > 5 && l[5] == ' ' ? 6 : 5;
        if (has_data_) data_ += '\n';
        data_ += l.substr(start);
        has_data_ = true;
    }
    return true;  // comments and other fields are ignored
}

bool SseParser::feed(const char* p, size_t n, const std::function<bool(const std::string&)>& on_event) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != '\n') { line_ += p[i]; continue; }
        if (!line(on_event)) return false;
    }
    return line_.size() + data_.size() <= kMaxBody;
}

bool SseParser::finish(const std::function<bool(const std::string&)>& on_event) {
    if (!line_.empty() && !line(on_event)) return false;
    return line(on_event);
}

std::string base64(const std::string& s) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < s.size(); i += 3) {
        unsigned v = (unsigned char)s[i] << 16;
        if (i + 1 < s.size()) v |= (unsigned char)s[i + 1] << 8;
        if (i + 2 < s.size()) v |= (unsigned char)s[i + 2];
        o += t[v >> 18 & 63];
        o += t[v >> 12 & 63];
        o += i + 1 < s.size() ? t[v >> 6 & 63] : '=';
        o += i + 2 < s.size() ? t[v & 63] : '=';
    }
    return o;
}

std::string header_value(const std::string& s) {
    bool safe = s.empty() || (s.front() != ' ' && s.front() != '\t' && s.back() != ' ' && s.back() != '\t');
    for (char c : s)
        if (!(c == '\t' || (c >= 0x20 && c <= 0x7E))) safe = false;
    if (s.rfind("=?base64?", 0) == 0 && s.size() >= 11 && s.compare(s.size() - 2, 2, "?=") == 0) safe = false;
    return safe ? s : "=?base64?" + base64(s) + "?=";
}

namespace {
bool walk_schema(const json& node, bool reachable, std::vector<std::string>& path, std::set<std::string>& seen, int depth,
                 std::vector<std::pair<std::string, std::vector<std::string>>>* out, std::string* why) {
    if (depth > 32) { *why = "schema nested too deeply"; return false; }
    if (node.is_array()) {
        for (auto& e : node)
            if (!walk_schema(e, false, path, seen, depth + 1, out, why)) return false;
        return true;
    }
    if (!node.is_object()) return true;
    if (node.contains("x-mcp-header")) {
        const json& h = node["x-mcp-header"];
        static const std::string token = "!#$%&'*+-.^_`|~";
        std::string name = h.is_string() ? h.get<std::string>() : "";
        bool ok = reachable && !path.empty() && !name.empty();
        for (char c : name)
            if (!std::isalnum((unsigned char)c) && token.find(c) == std::string::npos) ok = false;
        std::string type = str(node, "type");
        if (type != "string" && type != "integer" && type != "boolean") ok = false;
        if (!seen.insert(to_lower(name)).second) ok = false;
        if (!ok) { *why = "invalid x-mcp-header annotation"; return false; }
        out->emplace_back(name, path);
    }
    for (auto it = node.begin(); it != node.end(); ++it) {
        if (it.key() == "properties" && it->is_object()) {
            for (auto p = it->begin(); p != it->end(); ++p) {
                path.push_back(p.key());
                bool ok = walk_schema(p.value(), reachable, path, seen, depth + 1, out, why);
                path.pop_back();
                if (!ok) return false;
            }
        } else if (!walk_schema(it.value(), false, path, seen, depth + 1, out, why)) {
            return false;
        }
    }
    return true;
}
}  // namespace

bool header_annotations(const json& schema, std::vector<std::pair<std::string, std::vector<std::string>>>* out, std::string* why) {
    std::vector<std::string> path;
    std::set<std::string> seen;
    return walk_schema(schema, true, path, seen, 0, out, why);
}

std::string result_text(const json& result) {
    std::string out;
    bool had_text = false;
    auto add = [&](const std::string& s) {
        if (!out.empty()) out += '\n';
        out += s;
    };
    if (result.is_object() && result.contains("content") && result["content"].is_array()) {
        for (auto& c : result["content"]) {
            std::string type = str(c, "type");
            if (type == "text") { add(str(c, "text")); had_text = true; }
            else if (type == "image" || type == "audio") add("[" + type + " (" + brief(str(c, "mimeType"), 60) + ") not shown]");
            else if (type == "resource_link") add("[resource link: " + brief(str(c, "name"), 100) + " " + brief(str(c, "uri"), 200) + "]");
            else if (type == "resource" && c.contains("resource")) {
                std::string text = str(c["resource"], "text");
                add(text.empty() ? "[embedded resource " + brief(str(c["resource"], "uri"), 200) + "]" : text);
                had_text = had_text || !text.empty();
            }
        }
    }
    if (!had_text && result.is_object() && result.contains("structuredContent"))
        add(result["structuredContent"].dump(-1, ' ', false, json::error_handler_t::replace));
    if (out.empty()) out = "(no output)";
    if (out.size() > kMaxResult) {
        size_t k = kMaxResult;
        while (k > 0 && (static_cast<unsigned char>(out[k]) & 0xC0) == 0x80) --k;
        out = out.substr(0, k) + "... (truncated)";
    }
    if (result.is_object() && result.value("isError", false) == true) out = "Error reported by the tool: " + out;
    return out;
}

// ---------------------------------------------------------------- client

struct Client::Impl {
    ServerConfig cfg;
    const std::atomic<bool>* cancel = nullptr;
    HttpFn http;
    std::unique_ptr<platform::PipeProcess> proc;
    bool modern = true;
    std::string version = kModern;
    std::string session_id;  // legacy HTTP
    int next_id = 1;
    std::vector<RemoteTool> tools;

    bool is_http() const { return !cfg.url.empty(); }
    bool cancelled() const { return cancel && cancel->load(); }

    json request_body(int id, const std::string& method, json params) const {
        if (modern)
            params["_meta"] = {{"io.modelcontextprotocol/protocolVersion", version},
                               {"io.modelcontextprotocol/clientInfo", client_info()},
                               {"io.modelcontextprotocol/clientCapabilities", json::object()}};
        json m = {{"jsonrpc", "2.0"}, {"id", id}, {"method", method}};
        if (!params.is_null() && !params.empty()) m["params"] = params;
        return m;
    }

    static std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

    // ---- stdio

    bool spawn(std::string* error) {
        proc = std::make_unique<platform::PipeProcess>();
        std::vector<std::string> argv = {cfg.command};
        argv.insert(argv.end(), cfg.args.begin(), cfg.args.end());
        return proc->start(argv, cfg.env, cfg.cwd, error);
    }

    Reply died() {
        Reply r;
        r.closed = true;
        r.error = "the server process exited";
        std::string tail = proc ? proc->stderr_tail() : "";
        if (!trim(tail).empty()) {
            if (tail.size() > 300) tail = tail.substr(tail.size() - 300);
            r.error += ": " + brief(tail);
        }
        return r;
    }

    // Reads until the answer to one of `ids` arrives. A request from a legacy server is answered (ping) or refused.
    Reply await(const std::vector<int>& ids, Clock::time_point deadline, int* which) {
        std::string line;
        for (;;) {
            if (cancelled()) { Reply r; r.error = "cancelled"; return r; }
            int left = remaining(deadline);
            if (left <= 0) { Reply r; r.error = "timed out"; return r; }
            auto got = proc->read_line(line, std::min(left, 100));
            if (got == platform::PipeProcess::Read::Closed) return died();
            if (got != platform::PipeProcess::Read::Line) continue;
            json msg = json::parse(line, nullptr, false);
            if (!msg.is_object()) continue;  // a server that logs to stdout: skip the noise
            for (int id : ids)
                if (matches(msg, id)) {
                    if (which) *which = id;
                    return reply_from(msg);
                }
            if (!modern && msg.contains("method") && msg.contains("id")) {
                json resp = {{"jsonrpc", "2.0"}, {"id", msg["id"]}};
                if (str(msg, "method") == "ping") resp["result"] = json::object();
                else resp["error"] = {{"code", -32601}, {"message", "Method not supported by this client"}};
                proc->write_line(dump(resp));
            }
        }
    }

    Reply stdio_rpc(const std::string& method, const json& params, Clock::time_point deadline) {
        int id = next_id++;
        if (!proc || !proc->write_line(dump(request_body(id, method, params)))) return died();
        Reply r = await({id}, deadline, nullptr);
        if (!r.ok && !r.rpc_error && !r.closed && method != "initialize")
            proc->write_line(dump({{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"},
                                   {"params", {{"requestId", id}, {"reason", r.error}}}}));
        return r;
    }

    // ---- Streamable HTTP

    HttpRequest http_base(Clock::time_point deadline) const {
        HttpRequest q;
        q.method = "POST";
        q.url = cfg.url;
        q.timeout_ms = std::max(1000, remaining(deadline));
        q.cancel = cancel;
        q.headers = cfg.headers;
        q.headers.emplace_back("Content-Type", "application/json");
        q.headers.emplace_back("Accept", "application/json, text/event-stream");
        return q;
    }

    Reply http_send(const json& body, const std::vector<std::pair<std::string, std::string>>& extra, Clock::time_point deadline,
                    std::string* new_session) {
        HttpRequest q = http_base(deadline);
        for (auto& h : extra) q.headers.push_back(h);
        q.body = dump(body);
        const bool wants_reply = body.contains("id");
        const int id = wants_reply ? body["id"].get<int>() : 0;

        std::string raw;
        SseParser sse;
        json answer;
        bool found = false;
        int kind = 0;  // 1 = plain JSON, 2 = event stream
        auto on_event = [&](const std::string& data) {
            json m = json::parse(data, nullptr, false);
            if (!found && matches(m, id)) { answer = m; found = true; }
            return !found;  // stop reading once we have our answer
        };
        HttpResponse resp = http(q, [&](const char* d, size_t n) {
            if (remaining(deadline) <= 0) return false;
            if (!kind) {
                for (size_t i = 0; i < n && !kind; ++i)
                    if (!std::isspace((unsigned char)d[i])) kind = d[i] == '{' || d[i] == '[' ? 1 : 2;
            }
            if (kind == 2) return sse.feed(d, n, on_event);
            raw.append(d, n);
            return raw.size() <= kMaxBody;
        });

        Reply r;
        if (new_session)
            for (auto& [k, v] : resp.headers)
                if (to_lower(k) == "mcp-session-id") *new_session = v;
        if (kind == 2 && !found) sse.finish(on_event);
        if (!found && wants_reply) {
            const std::string& text = raw.empty() ? resp.body : raw;
            json m = json::parse(text, nullptr, false);
            // Error responses to unreadable requests may carry no id.
            if (matches(m, id) || (!resp.ok() && m.is_object() && m.contains("error"))) { answer = m; found = true; }
        }
        if (found) r = reply_from(answer);
        else if (!wants_reply && resp.ok()) r.ok = true;
        else if (cancelled()) r.error = "cancelled";
        else if (remaining(deadline) <= 0) r.error = "timed out";
        else if (resp.status == 0) r.error = resp.error.empty() ? "no response" : resp.error;
        else if (resp.status == 401 || resp.status == 403)
            r.error = "HTTP " + std::to_string(resp.status) + ": the server wants authorization (set \"headers\" in mcp.json)";
        else if (!resp.ok()) r.error = "HTTP " + std::to_string(resp.status);
        else r.error = resp.error.empty() ? "the server sent no response" : resp.error;
        r.http_status = resp.status;
        return r;
    }

    std::vector<std::pair<std::string, std::string>> legacy_headers() const {
        std::vector<std::pair<std::string, std::string>> h = {{"MCP-Protocol-Version", version}};
        if (!session_id.empty()) h.emplace_back("Mcp-Session-Id", session_id);
        return h;
    }

    Reply http_rpc(const std::string& method, const json& params, Clock::time_point deadline,
                   std::vector<std::pair<std::string, std::string>> extra = {}) {
        json body = request_body(next_id++, method, params);
        if (!modern) return http_send(body, legacy_headers(), deadline, nullptr);
        extra.emplace_back("MCP-Protocol-Version", version);
        extra.emplace_back("Mcp-Method", method);
        if (method == "tools/call") extra.emplace_back("Mcp-Name", header_value(str(params, "name")));
        return http_send(body, extra, deadline, nullptr);
    }

    Reply rpc(const std::string& method, const json& params, Clock::time_point deadline,
              std::vector<std::pair<std::string, std::string>> extra = {}) {
        return is_http() ? http_rpc(method, params, deadline, std::move(extra)) : stdio_rpc(method, params, deadline);
    }

    // ---- negotiation

    json initialize_params() const {
        return {{"protocolVersion", kLegacy}, {"capabilities", json::object()}, {"clientInfo", client_info()}};
    }

    bool accept_initialize(const Reply& r, json* capabilities, std::string* error) {
        std::string v = str(r.result, "protocolVersion");
        if (!kLegacyVersions.count(v)) { *error = "unsupported protocol version '" + brief(v, 40) + "'"; return false; }
        version = v;
        *capabilities = r.result.contains("capabilities") ? r.result["capabilities"] : json::object();
        return true;
    }

    // Looks at a server/discover outcome. 1 = use the modern protocol, 0 = use initialize, -1 = give up.
    int classify(const Reply& r, json* capabilities, std::string* error) {
        const json* list = nullptr;
        if (r.ok) {
            if (r.result.is_object() && r.result.contains("supportedVersions")) list = &r.result["supportedVersions"];
            if (!list) return 0;
        } else if (r.rpc_error && r.code == kUnsupportedVersion) {
            if (r.data.is_object() && r.data.contains("supported")) list = &r.data["supported"];
        } else if (r.rpc_error && (r.code == kMissingCapability || r.code == kHeaderMismatch)) {
            *error = r.error;
            return -1;
        } else {
            return 0;
        }
        bool legacy = false;
        if (list && list->is_array())
            for (auto& v : *list) {
                if (!v.is_string()) continue;
                if (v.get<std::string>() == kModern && r.ok) {
                    *capabilities = r.result.contains("capabilities") ? r.result["capabilities"] : json::object();
                    return 1;
                }
                if (kLegacyVersions.count(v.get<std::string>())) legacy = true;
            }
        if (legacy) return 0;
        *error = "the server does not support a protocol version this app speaks";
        return -1;
    }

    bool initialize_stdio(json* capabilities, Clock::time_point deadline, std::string* error) {
        modern = false;
        Reply r = stdio_rpc("initialize", initialize_params(), deadline);
        if (!r.ok) { *error = r.error; return false; }
        if (!accept_initialize(r, capabilities, error)) return false;
        proc->write_line(dump({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
        return true;
    }

    bool negotiate_stdio(json* capabilities, Clock::time_point deadline, std::string* error) {
        if (!spawn(error)) return false;
        modern = true;
        version = kModern;
        const int probe = next_id++;
        proc->write_line(dump(request_body(probe, "server/discover", json::object())));
        Reply r = await({probe}, std::min(deadline, after(cfg.probe_timeout_ms)), nullptr);
        if (r.closed) {  // some older servers exit on a request before initialize: start again without probing
            if (!spawn(error)) return false;
            return initialize_stdio(capabilities, deadline, error);
        }
        if (cancelled()) { *error = "cancelled"; return false; }
        if (r.ok || r.rpc_error) {
            int era = classify(r, capabilities, error);
            if (era < 0) return false;
            return era == 1 || initialize_stdio(capabilities, deadline, error);
        }
        // No answer yet: either a legacy server that ignores the probe or a modern one still starting up.
        // Send initialize as well and take whichever answer settles it.
        modern = false;
        const int init = next_id++;
        proc->write_line(dump(request_body(init, "initialize", initialize_params())));
        bool probe_pending = true, init_pending = true;
        std::string init_error = "timed out";
        while (probe_pending || init_pending) {
            std::vector<int> ids;
            if (probe_pending) ids.push_back(probe);
            if (init_pending) ids.push_back(init);
            int which = 0;
            Reply a = await(ids, deadline, &which);
            if (!a.ok && !a.rpc_error) { *error = a.error; return false; }
            if (which == init) {
                init_pending = false;
                if (a.ok) {
                    if (!accept_initialize(a, capabilities, error)) return false;
                    proc->write_line(dump({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
                    return true;
                }
                init_error = a.error;
            } else {
                probe_pending = false;
                json caps;
                std::string e;
                if (classify(a, &caps, &e) == 1) {
                    modern = true;
                    version = kModern;
                    *capabilities = caps;
                    return true;
                }
            }
        }
        *error = init_error;
        return false;
    }

    bool initialize_http(json* capabilities, Clock::time_point deadline, std::string* error) {
        modern = false;
        session_id.clear();
        std::string session;
        Reply r = http_send(request_body(next_id++, "initialize", initialize_params()), {}, deadline, &session);
        if (!r.ok) { *error = r.error; return false; }
        if (!accept_initialize(r, capabilities, error)) return false;
        session_id = session;
        Reply n = http_send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}, legacy_headers(), deadline, nullptr);
        if (!n.ok) { *error = n.error; return false; }
        return true;
    }

    bool negotiate_http(json* capabilities, Clock::time_point deadline, std::string* error) {
        modern = true;
        version = kModern;
        Reply r = http_rpc("server/discover", json::object(), deadline);
        if (r.ok || r.rpc_error) {
            int era = classify(r, capabilities, error);
            if (era < 0) return false;
            return era == 1 || initialize_http(capabilities, deadline, error);
        }
        // Legacy servers answer the unknown request with a 4xx; anything else is a real failure.
        if (r.http_status >= 400 && r.http_status < 500 && r.http_status != 401 && r.http_status != 403)
            return initialize_http(capabilities, deadline, error);
        *error = r.error;
        return false;
    }

    bool list_tools(Clock::time_point deadline, std::string* error) {
        tools.clear();
        std::string cursor;
        for (size_t page = 0; page < kMaxPages; ++page) {
            json params = json::object();
            if (!cursor.empty()) params["cursor"] = cursor;
            Reply r = rpc("tools/list", params, deadline);
            if (!r.ok) { *error = "tools/list failed: " + r.error; return false; }
            if (!r.result.is_object() || !r.result.contains("tools") || !r.result["tools"].is_array()) {
                *error = "tools/list returned no tool array";
                return false;
            }
            for (auto& t : r.result["tools"]) {
                RemoteTool rt;
                rt.name = str(t, "name");
                if (rt.name.empty() || tools.size() >= kMaxTools) continue;
                rt.description = str(t, "description");
                if (rt.description.empty()) rt.description = str(t, "title");
                if (t.contains("inputSchema") && t["inputSchema"].is_object()) rt.input_schema = t["inputSchema"];
                if (is_http() && modern) {
                    std::string why;
                    if (!header_annotations(rt.input_schema, &rt.header_params, &why)) {
                        log("mcp %s: tool %s rejected (%s)", cfg.name.c_str(), brief(rt.name, 80).c_str(), why.c_str());
                        continue;
                    }
                }
                tools.push_back(std::move(rt));
            }
            cursor = str(r.result, "nextCursor");
            if (cursor.empty()) break;
        }
        return true;
    }

    std::vector<std::pair<std::string, std::string>> param_headers(const std::string& tool, const json& args) const {
        std::vector<std::pair<std::string, std::string>> out;
        for (auto& t : tools) {
            if (t.name != tool) continue;
            for (auto& [name, path] : t.header_params) {
                const json* v = &args;
                for (auto& key : path) {
                    if (!v->is_object() || !v->contains(key)) { v = nullptr; break; }
                    v = &(*v)[key];
                }
                if (!v || v->is_null() || v->is_structured()) continue;
                out.emplace_back("Mcp-Param-" + name, header_value(v->is_string() ? v->get<std::string>() : v->dump()));
            }
        }
        return out;
    }
};

Client::Client(ServerConfig cfg, const std::atomic<bool>* cancel, HttpFn http) : impl_(std::make_unique<Impl>()) {
    impl_->cfg = std::move(cfg);
    impl_->cancel = cancel;
    impl_->http = http ? std::move(http) : HttpFn([](const HttpRequest& q, const DataCallback& d) { return http_request(q, d); });
}

Client::~Client() { close(); }

bool Client::connect(std::string* error) {
    Impl& m = *impl_;
    std::string err;
    json capabilities = json::object();
    auto deadline = after(m.cfg.startup_timeout_ms);
    bool ok = m.is_http() ? m.negotiate_http(&capabilities, deadline, &err) : m.negotiate_stdio(&capabilities, deadline, &err);
    if (ok) {
        // A server without the tools capability is fine, it just offers nothing we use.
        if (capabilities.is_object() && capabilities.contains("tools")) ok = m.list_tools(deadline, &err);
        else m.tools.clear();
    }
    if (!ok) {
        if (error) *error = err;
        close();
    }
    return ok;
}

const std::vector<RemoteTool>& Client::tools() const { return impl_->tools; }

std::string Client::protocol_version() const { return impl_->version; }

std::string Client::call(const std::string& tool, const json& args) {
    Impl& m = *impl_;
    auto deadline = after(m.cfg.timeout_ms);
    json params = {{"name", tool}, {"arguments", args.is_object() ? args : json::object()}};
    bool reinitialized = false;
    for (int round = 0; round < 4; ++round) {
        Reply r = m.rpc("tools/call", params, deadline, m.param_headers(tool, args));  // headers are HTTP only
        // Legacy HTTP: 404 for our session id means the server forgot it; the request was not run.
        if (!r.ok && m.is_http() && !m.modern && r.http_status == 404 && !m.session_id.empty() && !reinitialized) {
            reinitialized = true;
            json caps;
            std::string err;
            if (!m.initialize_http(&caps, deadline, &err)) return "Error: the MCP session expired and could not be renewed: " + err;
            continue;
        }
        if (!r.ok) return "Error: " + r.error;
        std::string type = str(r.result, "resultType");
        if (type.empty() || type == "complete") return result_text(r.result);
        if (type != "input_required") return "Error: the server sent an unknown result type";
        // We declare no client capabilities; only a bare requestState retry is something we can honour.
        if (r.result.contains("inputRequests") || !r.result.contains("requestState"))
            return "Error: this tool asks for interactive input, which is not supported";
        params["requestState"] = r.result["requestState"];
    }
    return "Error: the server did not finish the request";
}

bool Client::alive() {
    Impl& m = *impl_;
    return m.is_http() || (m.proc && m.proc->alive());
}

void Client::close() {
    Impl& m = *impl_;
    if (m.proc) {
        m.proc->close();
        m.proc.reset();
    }
    if (m.is_http() && !m.session_id.empty()) {  // tell a legacy server we are done (best effort)
        HttpRequest q = m.http_base(after(2000));
        q.method = "DELETE";
        q.cancel = nullptr;
        q.headers.emplace_back("Mcp-Session-Id", m.session_id);
        m.session_id.clear();
        m.http(q, nullptr);
    }
}

}  // namespace vc::mcp
