#include "net/http.h"

#include <windows.h>
#include <winhttp.h>

#include <fstream>

#include "util.h"
#include "version.h"

namespace vc {
namespace {

struct Handle {
    HINTERNET h = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET x) : h(x) {}
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::string win_error(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return "request timed out";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "host name could not be resolved (offline?)";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "cannot connect to server";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "connection error";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS/certificate failure";
    default: return "network error " + std::to_string(e);
    }
}

bool is_local_host(const std::wstring& host) {
    return host == L"localhost" || host == L"127.0.0.1" || host == L"::1" || host == L"[::1]";
}

// Opens session/connection/request and sends it; on success the response headers are ready.
struct Conn {
    Handle session, connect, request;
    int status = 0;
    uint64_t content_length = 0;
    bool has_length = false;
    std::string error;
};

bool open_and_send(Conn& c, const HttpRequest& req, const std::vector<std::pair<std::string, std::string>>& extra) {
    std::wstring wurl = widen(req.url);
    URL_COMPONENTS uc{sizeof(uc)};
    wchar_t host[256], path[4096], extra_info[2048];
    uc.lpszHostName = host; uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path; uc.dwUrlPathLength = ARRAYSIZE(path);
    uc.lpszExtraInfo = extra_info; uc.dwExtraInfoLength = ARRAYSIZE(extra_info);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { c.error = "invalid URL"; return false; }
    std::wstring whost(host, uc.dwHostNameLength);
    std::wstring wpath(path, uc.dwUrlPathLength);
    wpath.append(extra_info, uc.dwExtraInfoLength);
    if (wpath.empty()) wpath = L"/";
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;

    DWORD access = is_local_host(whost) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    c.session.h = WinHttpOpen(widen(user_agent()).c_str(), access, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c.session) { c.error = win_error(GetLastError()); return false; }
    WinHttpSetTimeouts(c.session.h, 10000, 15000, 60000, req.timeout_ms);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x2000 /*TLS1.3*/;
    WinHttpSetOption(c.session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    c.connect.h = WinHttpConnect(c.session.h, whost.c_str(), uc.nPort, 0);
    if (!c.connect) { c.error = win_error(GetLastError()); return false; }
    c.request.h = WinHttpOpenRequest(c.connect.h, widen(req.method).c_str(), wpath.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!c.request) { c.error = win_error(GetLastError()); return false; }

    std::wstring hdrs;
    for (auto& [k, v] : req.headers) hdrs += widen(k + ": " + v + "\r\n");
    for (auto& [k, v] : extra) hdrs += widen(k + ": " + v + "\r\n");
    if (!req.body.empty() && hdrs.find(L"Content-Type") == std::wstring::npos) hdrs += L"Content-Type: application/json\r\n";
    if (!hdrs.empty()) WinHttpAddRequestHeaders(c.request.h, hdrs.c_str(), (DWORD)hdrs.size(), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    if (!WinHttpSendRequest(c.request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            req.body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)req.body.data(), (DWORD)req.body.size(),
                            (DWORD)req.body.size(), 0) ||
        !WinHttpReceiveResponse(c.request.h, nullptr)) {
        c.error = win_error(GetLastError());
        return false;
    }
    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(c.request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
                        WINHTTP_NO_HEADER_INDEX);
    c.status = (int)status;
    wchar_t lenbuf[32];
    sz = sizeof(lenbuf);
    if (WinHttpQueryHeaders(c.request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenbuf, &sz, WINHTTP_NO_HEADER_INDEX)) {
        c.content_length = _wcstoui64(lenbuf, nullptr, 10);
        c.has_length = true;
    }
    return true;
}

std::vector<std::pair<std::string, std::string>> response_headers(Conn& c) {
    std::vector<std::pair<std::string, std::string>> out;
    DWORD sz = 0;
    WinHttpQueryHeaders(c.request.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &sz, WINHTTP_NO_HEADER_INDEX);
    if (!sz) return out;
    std::wstring raw(sz / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(c.request.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &sz,
                             WINHTTP_NO_HEADER_INDEX))
        return out;
    std::string text = narrow(std::wstring(raw.c_str()));
    for (size_t start = 0, end; (end = text.find("\r\n", start)) != std::string::npos; start = end + 2) {
        std::string line = text.substr(start, end - start);
        size_t colon = line.find(':');
        if (colon != std::string::npos) out.emplace_back(line.substr(0, colon), trim(line.substr(colon + 1)));
    }
    return out;
}

// Reads the body, delivering chunks to `sink`. Returns false on transport error/cancel (sets error).
bool read_body(Conn& c, const std::atomic<bool>* cancel, const std::function<bool(const char*, size_t)>& sink) {
    std::vector<char> buf(64 * 1024);
    for (;;) {
        if (cancel && cancel->load()) { c.error = "cancelled"; return false; }
        // Read only what has arrived: a full-buffer read would sit on a live stream (SSE) until it ends.
        DWORD avail = 0, got = 0;
        if (!WinHttpQueryDataAvailable(c.request.h, &avail) ||
            (avail && !WinHttpReadData(c.request.h, buf.data(), (std::min)(avail, (DWORD)buf.size()), &got))) {
            c.error = win_error(GetLastError());
            return false;
        }
        if (got == 0) return true;
        if (!sink(buf.data(), got)) { c.error = "cancelled"; return false; }
    }
}

}  // namespace

std::string user_agent() { return std::string("VoiceController/") + VC_VERSION_STRING; }

HttpResponse http_request(const HttpRequest& req, const DataCallback& on_data) {
    HttpResponse r;
    Conn c;
    if (!open_and_send(c, req, {})) { r.error = c.error; return r; }
    r.status = c.status;
    r.headers = response_headers(c);
    bool stream = on_data && c.status >= 200 && c.status < 300;
    bool ok = read_body(c, req.cancel, [&](const char* d, size_t n) {
        if (stream) return on_data(d, n);
        r.body.append(d, n);
        return true;
    });
    if (!ok) r.error = c.error;
    return r;
}

bool http_download(const std::string& url, const std::filesystem::path& dest, const DownloadOptions& opt, std::string* error) {
    auto fail = [&](const std::string& m) { if (error) *error = m; return false; };
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    std::filesystem::path part = dest;
    part += L".part";

    uint64_t have = std::filesystem::exists(part, ec) ? std::filesystem::file_size(part, ec) : 0;
    HttpRequest req;
    req.url = url;
    req.timeout_ms = 30000;
    req.cancel = opt.cancel;
    std::vector<std::pair<std::string, std::string>> extra;
    if (have) extra.push_back({"Range", "bytes=" + std::to_string(have) + "-"});

    Conn c;
    if (!open_and_send(c, req, extra)) return fail(c.error);
    if (c.status == 416) {  // already complete
        std::filesystem::rename(part, dest, ec);
        return ec ? fail("rename failed: " + ec.message()) : true;
    }
    if (c.status != 200 && c.status != 206) return fail("HTTP " + std::to_string(c.status));
    bool resumed = c.status == 206;
    if (!resumed) have = 0;
    uint64_t total = c.has_length ? c.content_length + have : 0;

    std::ofstream out(part, std::ios::binary | (resumed ? std::ios::app : std::ios::trunc));
    if (!out) return fail("cannot write " + narrow(part.wstring()));
    uint64_t done = have;
    ULONGLONG last_report = 0;
    bool ok = read_body(c, opt.cancel, [&](const char* d, size_t n) {
        out.write(d, (std::streamsize)n);
        done += n;
        ULONGLONG now = GetTickCount64();
        if (opt.progress && now - last_report > 100) { last_report = now; opt.progress(done, total); }
        return (bool)out;
    });
    out.close();
    if (!ok) return fail(c.error);
    if (opt.progress) opt.progress(done, total ? total : done);
    std::filesystem::remove(dest, ec);
    std::filesystem::rename(part, dest, ec);
    if (ec) return fail("rename failed: " + ec.message());
    return true;
}

}  // namespace vc
