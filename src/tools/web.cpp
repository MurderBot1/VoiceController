// Web & browser: open_url, web_search
#include <windows.h>
#include <shellapi.h>

#include "tools/builtin.h"
#include "util.h"

namespace vc::tools {
namespace {
bool open_target(const std::string& url) {
    return (INT_PTR)ShellExecuteW(nullptr, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}
}  // namespace

void register_web_tools(Registry& r) {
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
}

}  // namespace vc::tools
