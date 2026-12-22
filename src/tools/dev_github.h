#pragma once
// CI results from GitHub's REST API, using the app's own HTTP client.
#include <string>

#include "net/http.h"

namespace vc::dev {

// `slug` is "owner/repo"; `branch` and `token` may be empty.
HttpRequest ci_request(const std::string& slug, const std::string& branch, const std::string& token);
// The answer to speak or show. Lines after `preamble` come from GitHub and are data.
std::string format_ci_runs(const HttpResponse& res, const std::string& slug, const std::string& branch, bool have_token,
                           const std::string& preamble);

}  // namespace vc::dev
