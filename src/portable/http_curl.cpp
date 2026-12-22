// libcurl implementation of net/http.h for macOS and Linux (Windows uses WinHTTP in net/http.cpp).
#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <mutex>

#include "net/http.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {

void ensure_curl_init() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

struct Easy {
    CURL* h;
    curl_slist* headers = nullptr;
    Easy() { ensure_curl_init(); h = curl_easy_init(); }
    ~Easy() {
        if (headers) curl_slist_free_all(headers);
        if (h) curl_easy_cleanup(h);
    }
    Easy(const Easy&) = delete;
    Easy& operator=(const Easy&) = delete;
};

struct Transfer {
    const std::atomic<bool>* cancel = nullptr;
    std::function<bool(const char*, size_t)> sink;  // return false to abort
    bool sink_aborted = false;
    std::function<void()> on_tick;
};

size_t write_cb(char* p, size_t sz, size_t n, void* user) {
    auto* t = static_cast<Transfer*>(user);
    if (!t->sink(p, sz * n)) { t->sink_aborted = true; return 0; }
    return sz * n;
}

int progress_cb(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* t = static_cast<Transfer*>(user);
    if (t->cancel && t->cancel->load()) return 1;
    if (t->on_tick) t->on_tick();
    return 0;
}

std::string curl_error(CURLcode rc, const char* detail) {
    switch (rc) {
    case CURLE_OPERATION_TIMEDOUT: return "request timed out";
    case CURLE_COULDNT_RESOLVE_HOST: return "host name could not be resolved (offline?)";
    case CURLE_COULDNT_CONNECT: return "cannot connect to server";
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION: return "TLS/certificate failure";
    default: {
        std::string m = std::string("network error ") + std::to_string((int)rc);
        if (detail && *detail) m += std::string(" (") + detail + ")";
        return m;
    }
    }
}

void configure(Easy& e, const HttpRequest& req, const std::vector<std::pair<std::string, std::string>>& extra, Transfer& t,
               char* errbuf) {
    CURL* h = e.h;
    curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, req.method.c_str());
    if (req.method == "HEAD") curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, user_agent().c_str());
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    // "timeout_ms" is per receive (like WinHTTP): abort when the transfer stalls for that long.
    long stall_s = std::max(1, req.timeout_ms / 1000);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, stall_s);
    curl_easy_setopt(h, CURLOPT_NOPROXY, "localhost,127.0.0.1,::1");
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");  // let curl decode gzip/br transparently

    bool has_ct = false;
    for (auto& [k, v] : req.headers) {
        e.headers = curl_slist_append(e.headers, (k + ": " + v).c_str());
        if (to_lower(k) == "content-type") has_ct = true;
    }
    for (auto& [k, v] : extra) e.headers = curl_slist_append(e.headers, (k + ": " + v).c_str());
    if (!req.body.empty() && !has_ct) e.headers = curl_slist_append(e.headers, "Content-Type: application/json");
    // Without this curl adds "Expect: 100-continue" for large bodies, which some servers handle badly.
    e.headers = curl_slist_append(e.headers, "Expect:");
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, e.headers);
    if (!req.body.empty() || req.method == "POST" || req.method == "PUT" || req.method == "PATCH") {
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, req.body.data());
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)req.body.size());
    }
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress_cb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &t);
}

size_t header_cb(char* p, size_t sz, size_t n, void* user) {
    auto* out = static_cast<std::vector<std::pair<std::string, std::string>>*>(user);
    std::string line(p, sz * n);
    if (line.rfind("HTTP/", 0) == 0) out->clear();  // a redirect or 100-continue starts a new block
    size_t colon = line.find(':');
    if (colon != std::string::npos) out->emplace_back(line.substr(0, colon), trim(line.substr(colon + 1)));
    return sz * n;
}

long response_code(CURL* h) {
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    return code;
}

}  // namespace

std::string user_agent() { return std::string("VoiceController/") + VC_VERSION_STRING; }

HttpResponse http_request(const HttpRequest& req, const DataCallback& on_data) {
    HttpResponse r;
    Easy e;
    if (!e.h) { r.error = "could not initialise libcurl"; return r; }
    char errbuf[CURL_ERROR_SIZE] = {};
    Transfer t;
    t.cancel = req.cancel;
    t.sink = [&](const char* d, size_t n) {
        // Only 2xx bodies are streamed; error bodies are collected so callers can parse the message.
        long code = response_code(e.h);
        if (on_data && code >= 200 && code < 300) return on_data(d, n);
        r.body.append(d, n);
        return true;
    };
    configure(e, req, {}, t, errbuf);
    curl_easy_setopt(e.h, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(e.h, CURLOPT_HEADERDATA, &r.headers);
    CURLcode rc = curl_easy_perform(e.h);
    r.status = (int)response_code(e.h);
    if (rc != CURLE_OK) {
        if (t.sink_aborted || rc == CURLE_ABORTED_BY_CALLBACK || (req.cancel && req.cancel->load())) r.error = "cancelled";
        else r.error = curl_error(rc, errbuf);
    }
    return r;
}

bool http_download(const std::string& url, const std::filesystem::path& dest, const DownloadOptions& opt, std::string* error) {
    auto fail = [&](const std::string& m) { if (error) *error = m; return false; };
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    std::filesystem::path part = dest;
    part += ".part";

    uint64_t have = std::filesystem::exists(part, ec) ? std::filesystem::file_size(part, ec) : 0;
    HttpRequest req;
    req.url = url;
    req.timeout_ms = 30000;
    req.cancel = opt.cancel;

    Easy e;
    if (!e.h) return fail("could not initialise libcurl");
    char errbuf[CURL_ERROR_SIZE] = {};
    std::ofstream out;
    bool opened = false;
    uint64_t done = 0, total = 0;
    long final_code = 0;
    auto last_report = std::chrono::steady_clock::now();
    Transfer t;
    t.cancel = opt.cancel;
    t.sink = [&](const char* d, size_t n) {
        if (!opened) {
            long code = response_code(e.h);
            final_code = code;
            if (code != 200 && code != 206) return true;  // swallow error bodies (416 = already complete)
            bool resumed = code == 206;
            if (!resumed) have = 0;
            curl_off_t len = -1;
            curl_easy_getinfo(e.h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
            total = len > 0 ? (uint64_t)len + have : 0;
            out.open(part, std::ios::binary | (resumed ? std::ios::app : std::ios::trunc));
            if (!out) return false;
            done = have;
            opened = true;
        }
        if (!opened) return true;
        out.write(d, (std::streamsize)n);
        done += n;
        auto now = std::chrono::steady_clock::now();
        if (opt.progress && now - last_report > std::chrono::milliseconds(100)) { last_report = now; opt.progress(done, total); }
        return (bool)out;
    };
    configure(e, req, {}, t, errbuf);
    if (have) curl_easy_setopt(e.h, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)have);
    CURLcode rc = curl_easy_perform(e.h);
    long code = response_code(e.h);
    if (out.is_open()) out.close();
    if (code == 416 && have) {  // already complete
        std::filesystem::remove(dest, ec);
        std::filesystem::rename(part, dest, ec);
        return ec ? fail("rename failed: " + ec.message()) : true;
    }
    if (rc != CURLE_OK) {
        if (t.sink_aborted || rc == CURLE_ABORTED_BY_CALLBACK || (opt.cancel && opt.cancel->load())) return fail("cancelled");
        return fail(curl_error(rc, errbuf));
    }
    (void)final_code;
    if (code != 200 && code != 206) return fail("HTTP " + std::to_string(code));
    if (opt.progress) opt.progress(done, total ? total : done);
    std::filesystem::remove(dest, ec);
    std::filesystem::rename(part, dest, ec);
    if (ec) return fail("rename failed: " + ec.message());
    return true;
}

}  // namespace vc
