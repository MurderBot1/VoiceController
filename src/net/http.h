#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vc {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeout_ms = 60000;                      // per receive
    const std::atomic<bool>* cancel = nullptr;   // set to abort
};

struct HttpResponse {
    int status = 0;
    std::string body;   // full body unless a streaming callback consumed a 2xx body
    std::string error;  // transport-level error (DNS, TLS, timeout, cancelled...)
    std::vector<std::pair<std::string, std::string>> headers;  // response headers, names as sent
    bool ok() const { return status >= 200 && status < 300; }
};

// Return false from the callback to abort the transfer.
using DataCallback = std::function<bool(const char* data, size_t n)>;

// Synchronous request. With `on_data`, 2xx bodies are streamed to the callback (used for NDJSON/SSE);
// error bodies are still collected into HttpResponse::body.
HttpResponse http_request(const HttpRequest& req, const DataCallback& on_data = nullptr);

struct DownloadOptions {
    std::function<void(uint64_t done, uint64_t total)> progress;
    const std::atomic<bool>* cancel = nullptr;
};

// Resumable download to `dest` (uses dest + ".part"). Returns true on success.
bool http_download(const std::string& url, const std::filesystem::path& dest, const DownloadOptions& opt,
                   std::string* error);

std::string user_agent();

}  // namespace vc
