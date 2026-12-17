// Shared pure logic for the macOS/Linux browser tools (A12 browser-unix) plus registration of the six browser tools
// with names, schemas, descriptions, tiers and messages identical to the Windows tool set (src/tools/browser.cpp).
#include "posix/browser_common.h"

#include <algorithm>
#include <cctype>

#include "tools/builtin.h"
#include "util.h"

namespace vc::tools::browser {
namespace {

std::string lower_ascii(const std::string& s) { return to_lower(s); }

bool equals_any(const std::string& s, std::initializer_list<const char*> list) {
    for (auto* item : list)
        if (s == item) return true;
    return false;
}

}  // namespace

// ---- URL validation ------------------------------------------------------------------------------------------------

std::string normalize_navigate_url(const std::string& input, std::string* err) {
    if (err) err->clear();
    std::string url = trim(input);
    if (url.empty()) {
        if (err) *err = "no URL.";
        return {};
    }
    std::string lower = lower_ascii(url);
    if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
        if (lower.find("://") != std::string::npos || lower.rfind("javascript:", 0) == 0 ||
            lower.rfind("data:", 0) == 0 || lower.rfind("file:", 0) == 0) {
            if (err) *err = "only http and https addresses are allowed.";
            return {};
        }
        url = "https://" + url;
    }
    return url;
}

// ---- browser names -------------------------------------------------------------------------------------------------

bool is_browser_process_name(const std::string& process) {
    std::string l = lower_ascii(trim(process));
    if (l.size() > 4 && l.compare(l.size() - 4, 4, ".exe") == 0) l = l.substr(0, l.size() - 4);
    return equals_any(l, {"chrome", "google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "msedge",
                          "microsoft-edge", "firefox", "firefox-esr", "firefox-bin", "brave", "brave-browser", "opera",
                          "vivaldi", "vivaldi-stable", "arc"});
}

bool is_browser_bundle_id(const std::string& bundle_id) {
    std::string l = lower_ascii(trim(bundle_id));
    static const char* kIds[] = {
        "com.apple.safari",
        "com.apple.safaritechnologypreview",
        "com.google.chrome",
        "com.google.chrome.canary",
        "com.google.chrome.beta",
        "com.google.chrome.dev",
        "org.chromium.chromium",
        "com.microsoft.edgemac",
        "com.microsoft.edgemac.beta",
        "com.microsoft.edgemac.dev",
        "com.microsoft.edgemac.canary",
        "org.mozilla.firefox",
        "org.mozilla.firefoxdeveloperedition",
        "org.mozilla.nightly",
        "com.brave.browser",
        "com.brave.browser.beta",
        "com.brave.browser.nightly",
        "company.thebrowser.browser",  // Arc
        "com.operasoftware.opera",
        "com.vivaldi.vivaldi",
    };
    for (auto* id : kIds)
        if (l == id) return true;
    return false;
}

bool is_browser_app_name(const std::string& app_name) {
    std::string l = lower_ascii(trim(app_name));
    if (l.empty()) return false;
    if (equals_any(l, {"safari", "firefox", "firefox-esr", "firefox esr", "firefox developer edition", "firefox nightly",
                       "chromium", "chromium-browser", "chromium browser", "chrome", "google-chrome", "google chrome",
                       "google chrome canary", "google chrome beta", "microsoft edge", "msedge", "brave",
                       "brave-browser", "brave browser", "opera", "vivaldi", "arc", "safari technology preview"}))
        return true;
    // Longer variant names such as "Google Chrome Beta" or "Firefox Nightly".
    return l.rfind("google chrome", 0) == 0 || l.rfind("firefox", 0) == 0 || l.rfind("chromium", 0) == 0 ||
           l.rfind("microsoft edge", 0) == 0 || l.rfind("brave", 0) == 0 || l.rfind("vivaldi", 0) == 0;
}

// ---- role mapping --------------------------------------------------------------------------------------------------

const char* mac_role_for(const std::string& ax_role) {
    if (ax_role == "AXLink") return "link";
    if (ax_role == "AXButton" || ax_role == "AXMenuButton") return "button";
    if (ax_role == "AXTextField" || ax_role == "AXTextArea") return "textbox";
    if (ax_role == "AXCheckBox") return "checkbox";
    if (ax_role == "AXRadioButton") return "radio";
    if (ax_role == "AXPopUpButton" || ax_role == "AXComboBox") return "dropdown";
    if (ax_role == "AXMenuItem") return "menuitem";
    if (ax_role == "AXTab") return "tab";
    return "";
}

const char* linux_role_for(uint32_t atspi_role) {
    switch (atspi_role) {
        case 7: return "checkbox";   // ATSPI_ROLE_CHECK_BOX
        case 11: return "dropdown";  // ATSPI_ROLE_COMBO_BOX
        case 32: return "item";      // ATSPI_ROLE_LIST_ITEM
        case 35: return "menuitem";  // ATSPI_ROLE_MENU_ITEM
        case 37: return "tab";       // ATSPI_ROLE_PAGE_TAB
        case 40: return "textbox";   // ATSPI_ROLE_PASSWORD_TEXT (password field, refused when typing)
        case 43: return "button";    // ATSPI_ROLE_PUSH_BUTTON
        case 44: return "radio";     // ATSPI_ROLE_RADIO_BUTTON
        case 62: return "button";    // ATSPI_ROLE_TOGGLE_BUTTON
        case 79: return "textbox";   // ATSPI_ROLE_ENTRY
        case 88: return "link";      // ATSPI_ROLE_LINK
        default: return "";
    }
}

bool linux_role_is_password(uint32_t atspi_role) { return atspi_role == 40; }

bool is_address_field_name(const std::string& name) {
    std::string l = lower_ascii(name);
    return l.find("address") != std::string::npos || l.find("url") != std::string::npos;
}

// ---- element collection / resolution -------------------------------------------------------------------------------

std::string element_dedupe_key(const std::string& role, const std::string& name, int x, int y) {
    return role + "|" + name + "|" + std::to_string(x) + "," + std::to_string(y);
}

bool accept_element(std::vector<std::string>& seen, const std::string& role, const std::string& raw_name, int x, int y,
                    int w, int h, bool has_extents, bool password, ElementInfo* out) {
    if (has_extents && (w < 3 || h < 3)) return false;
    std::string name = trim(raw_name);
    if (name.empty() && role != "textbox") return false;
    if (name.size() > 90) name = name.substr(0, 87) + "...";
    std::string key = element_dedupe_key(role, name, x, y);
    if (std::find(seen.begin(), seen.end(), key) != seen.end()) return false;
    seen.push_back(key);
    if (out) {
        out->role = role;
        out->name = name;
        out->x = x;
        out->y = y;
        out->w = w;
        out->h = h;
        out->password = password;
    }
    return true;
}

ResolveResult resolve_element(const std::vector<ElementInfo>& elements, const json& args) {
    ResolveResult r;
    if (elements.empty()) {
        r.error = kErrNoSnapshot;
        return r;
    }
    if (args.is_object() && args.contains("id") && args["id"].is_number()) {
        int id = args["id"].get<int>();
        if (id < 1 || id > (int)elements.size()) {
            r.error = "No element [" + std::to_string(id) + "] in the last snapshot.";
            return r;
        }
        r.ok = true;
        r.index = (size_t)(id - 1);
        return r;
    }
    std::string q = lower_ascii(trim(arg_string(args, {"text", "target"})));
    if (q.empty()) {
        r.error = "Give the element number (id) from browser_snapshot, or its text.";
        return r;
    }
    int exact = -1, partial = -1, matches = 0;
    for (size_t i = 0; i < elements.size(); ++i) {
        std::string n = lower_ascii(elements[i].name);
        if (n == q && exact < 0) exact = (int)i;
        if (n.find(q) != std::string::npos) {
            ++matches;
            if (partial < 0) partial = (int)i;
        }
    }
    int pick = exact >= 0 ? exact : partial;
    if (pick < 0) {
        r.error = "No visible element matches '" + q + "'. Call browser_snapshot to see what is on the page.";
        return r;
    }
    r.ok = true;
    r.index = (size_t)pick;
    if (matches > 1) r.note = " (" + std::to_string(matches) + " elements matched; used [" + std::to_string(pick + 1) + "])";
    return r;
}

bool wants_auto_snapshot(const json& args) {
    if (!args.is_object()) return false;
    if (args.contains("id") && args["id"].is_number()) return false;
    return !trim(arg_string(args, {"text", "target"})).empty();
}

std::string window_guard_error(const std::string& snapshot_window, const std::string& front_browser) {
    if (!snapshot_window.empty() && !front_browser.empty() && snapshot_window != front_browser)
        return "A different browser window is in front than the one in the last snapshot. Call browser_snapshot again.";
    return {};
}

// ---- argument helpers ----------------------------------------------------------------------------------------------

bool arg_bool(const json& args, const char* key, bool def) {
    if (!args.is_object() || !args.contains(key)) return def;
    const json& v = args[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_string()) {
        std::string s = lower_ascii(trim(v.get<std::string>()));
        if (s == "true" || s == "1" || s == "yes") return true;
        if (s == "false" || s == "0" || s == "no" || s.empty()) return false;
        return def;
    }
    if (v.is_number()) return v.get<double>() != 0.0;
    return def;
}

int arg_int_clamped(const json& args, const char* key, int def, int lo, int hi) {
    int v = def;
    if (args.is_object() && args.contains(key)) {
        const json& x = args[key];
        if (x.is_number()) v = x.get<int>();
        else if (x.is_string()) {
            try {
                v = std::stoi(trim(x.get<std::string>()));
            } catch (...) {
                v = def;
            }
        }
    }
    return std::clamp(v, lo, hi);
}

std::string arg_string(const json& args, std::initializer_list<const char*> keys, const std::string& def) {
    if (!args.is_object()) return def;
    for (auto* k : keys) {
        if (args.contains(k) && args[k].is_string()) return args[k].get<std::string>();
    }
    return def;
}

TypeArgs parse_type_args(const json& args) {
    TypeArgs t;
    t.text = arg_string(args, {"text_to_type", "value"}, "");
    if (args.is_object() && args.contains("id") && args["id"].is_number()) {
        t.has_id = true;
        t.id = args["id"].get<int>();
    }
    t.target = arg_string(args, {"target"}, "");
    t.has_target = t.has_id || !trim(t.target).empty();
    t.clear = arg_bool(args, "clear", true);
    t.submit = arg_bool(args, "submit", false);
    if (t.text.empty()) t.error = "give the text to type in `value`.";
    else if (t.text.size() > 2000) t.error = "text too long (max 2000 characters).";
    return t;
}

// ---- formatting ----------------------------------------------------------------------------------------------------

std::string clip_text(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

std::string element_label(const std::string& role, const std::string& name) { return role + " '" + name + "'"; }

std::string format_snapshot(const std::string& title, const std::string& url, const std::vector<ElementInfo>& found,
                            bool whole, bool page_scoped) {
    std::string out = "Page: " + clip_text(title, 120) + "\n";
    if (!url.empty()) out += "URL: " + clip_text(url, 200) + "\n";
    if (found.empty())
        return out +
               "No visible interactive elements found. The page may still be loading, or the browser has not exposed "
               "its accessibility tree yet; try again in a moment.";
    if (!whole && !page_scoped)
        out += "(page content was not exposed separately; the list may include browser buttons)\n";
    out += "Elements (" + std::to_string(found.size()) + " shown; use the number with browser_click / browser_type):\n";
    int i = 1;
    for (auto& f : found) {
        out += "[" + std::to_string(i++) + "] " + f.role;
        if (!f.name.empty()) out += " \"" + f.name + "\"";
        out += "\n";
    }
    return out;
}

std::string click_result(const std::string& role, const std::string& name, const std::string& note) {
    return "Clicked " + element_label(role, name) + note;
}

std::string type_result(size_t chars, const std::string& what, bool submit) {
    return "Typed " + std::to_string(chars) + " characters into " + what + (submit ? " and pressed Enter" : "");
}

std::string navigate_result(const std::string& url) {
    return "Navigating to " + url + ". Call browser_snapshot to see the page.";
}

std::string format_tab_lines(const std::vector<TabInfo>& tabs, size_t limit) {
    std::string out;
    for (size_t i = 0; i < tabs.size() && i < limit; ++i)
        out += "[" + std::to_string(i + 1) + "] \"" + clip_text(tabs[i].name, 80) + "\"" +
               (tabs[i].selected ? " (active)" : "") + "\n";
    return out;
}

int pick_tab(const std::vector<TabInfo>& tabs, const json& args) {
    if (args.is_object() && args.contains("id") && args["id"].is_number()) return args["id"].get<int>() - 1;
    std::string q = lower_ascii(trim(arg_string(args, {"target"}, "")));
    if (q.empty()) return -1;
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (lower_ascii(tabs[i].name).find(q) != std::string::npos) return (int)i;
    }
    return -1;
}

const char* key_action_name(KeyAction a) {
    switch (a) {
        case KeyAction::SelectAll: return "select_all";
        case KeyAction::AddressBar: return "address_bar";
        case KeyAction::NewTab: return "new_tab";
        case KeyAction::CloseTab: return "close_tab";
        case KeyAction::Enter: return "enter";
        default: return "unknown";
    }
}

}  // namespace vc::tools::browser

namespace vc::tools {

// Registered from builtin_unix.cpp (requested call: register_browser_tools_unix(r) inside register_full_unix_tools).
// Names, descriptions, schemas and tiers are identical to the Windows register_browser_tools().
void register_browser_tools_unix(Registry& r) {
    using namespace browser;
    r.add({"browser_snapshot",
           "List the visible interactive elements (links, buttons, text boxes, checkboxes...) of the page in the user's web browser, "
           "each with a number. ALWAYS call this before browser_click or browser_type so you know the element numbers. "
           "Also reports the page title and URL.",
           schema_object({{"scope", prop_enum("page = the web page (default); browser = also tabs and toolbar buttons", {"page", "browser"})},
                          {"max", prop_int("Maximum number of elements (default 60)")}}),
           Tier::Moderate, [](const json& a) { return browser_snapshot_impl(a); }, nullptr});

    r.add({"browser_click",
           "Click an element on the web page in the user's browser. Use the element number (id) from the latest browser_snapshot, "
           "or the element's visible text.",
           schema_object({{"id", prop_int("Element number from browser_snapshot")}, {"text", prop_string("Visible text of the element (alternative to id)")}}),
           Tier::Moderate, [](const json& a) { return browser_click_impl(a); }, nullptr});

    r.add({"browser_type",
           "Type text into a text box on the web page. Give the text box number (id) from browser_snapshot, or its label (target); "
           "with neither it types into the field that already has focus. Replaces existing text unless clear=false. "
           "Never works on password fields.",
           schema_object({{"value", prop_string("The text to type")},
                          {"id", prop_int("Text box number from browser_snapshot")},
                          {"target", prop_string("Text box label (alternative to id)")},
                          {"submit", prop_enum("Press Enter afterwards (true/false)", {"true", "false"})},
                          {"clear", prop_enum("Replace existing text (default true)", {"true", "false"})}},
                         {"value"}),
           Tier::Moderate,
           [](const json& a) {
               json b = a;  // models often send booleans as strings
               for (const char* k : {"submit", "clear"})
                   if (b.is_object() && b.contains(k) && b[k].is_string()) b[k] = (b[k].get<std::string>() == "true");
               return browser_type_impl(b);
           },
           nullptr});

    r.add({"browser_navigate", "Go to a web address in the current browser tab (http/https).",
           schema_object({{"url", prop_string("Address, e.g. https://example.com or example.com")}}, {"url"}), Tier::Moderate,
           [](const json& a) { return browser_navigate_impl(a); }, nullptr});

    r.add({"browser_get_text", "Read the visible text of the current web page (for summarising or finding information).",
           schema_object({{"max_chars", prop_int("Maximum characters to return (default 3000, max 10000)")}}), Tier::Moderate,
           [](const json& a) { return browser_get_text_impl(a); }, nullptr});

    r.add({"browser_tabs", "List, switch, open or close browser tabs.",
           schema_object({{"action", prop_enum("What to do", {"list", "switch", "new", "close"})},
                          {"id", prop_int("Tab number from the list (for switch)")},
                          {"target", prop_string("Part of the tab title (for switch)")}},
                         {"action"}),
           Tier::Moderate, [](const json& a) { return browser_tabs_impl(a); }, nullptr});
}

}  // namespace vc::tools
