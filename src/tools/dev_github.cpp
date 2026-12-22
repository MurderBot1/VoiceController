#include "tools/dev_github.h"

#include <cctype>
#include <cstdio>
#include <nlohmann/json.hpp>

namespace vc::dev {
using nlohmann::json;

namespace {
std::string url_encode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else {
            char hex[4];
            std::snprintf(hex, sizeof(hex), "%%%02X", c);
            out += hex;
        }
    }
    return out;
}
std::string field(const json& o, const char* key) {
    return o.is_object() && o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string();
}
}  // namespace

HttpRequest ci_request(const std::string& slug, const std::string& branch, const std::string& token) {
    HttpRequest r;
    r.url = "https://api.github.com/repos/" + slug + "/actions/runs?per_page=6";
    if (!branch.empty()) r.url += "&branch=" + url_encode(branch);
    r.headers = {{"Accept", "application/vnd.github+json"}, {"X-GitHub-Api-Version", "2022-11-28"}, {"User-Agent", "VoiceController"}};
    // A token with a line break would add headers of its own.
    if (!token.empty() && token.find_first_of("\r\n \t") == std::string::npos) r.headers.push_back({"Authorization", "Bearer " + token});
    r.timeout_ms = 30000;
    return r;
}

std::string format_ci_runs(const HttpResponse& res, const std::string& slug, const std::string& branch, bool have_token,
                           const std::string& preamble) {
    if (res.status == 0) return "Error: could not reach GitHub: " + res.error;
    if (res.status == 401) return "Error: GitHub refused the saved token. Save a new one in Settings.";
    if (res.status == 404)
        return "Error: GitHub shows no repository " + slug +
               (have_token ? " to the saved token (it needs read access to Actions)."
                           : ". For a private repository, save a GitHub token in Settings.");
    if (res.status == 403 || res.status == 429)
        return std::string("Error: GitHub refused the request") +
               (have_token ? " (rate limit, or the token lacks access to Actions)." : " (rate limit; a saved GitHub token raises it).");
    if (!res.ok()) return "Error: GitHub answered HTTP " + std::to_string(res.status) + ".";
    const json j = json::parse(res.body, nullptr, false);
    if (!j.is_object() || !j.contains("workflow_runs") || !j["workflow_runs"].is_array()) return "Error: unexpected answer from GitHub.";
    const json& runs = j["workflow_runs"];
    if (runs.empty()) return "No CI runs found for " + slug + (branch.empty() ? "." : " on branch " + branch + ".");
    std::string out = "CI runs for " + slug + (branch.empty() ? "" : " on " + branch) + ", newest first.\n" + preamble;
    for (auto& e : runs) {
        const std::string state = field(e, "conclusion").empty() ? field(e, "status") : field(e, "conclusion");
        out += state + ": " + field(e, "name") + " - " + field(e, "display_title") + " (" + field(e, "created_at") + ")\n";
    }
    return out;
}

}  // namespace vc::dev
