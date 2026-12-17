// Headless tests for the shared browser-tool logic (A12 browser-unix): role mapping tables, URL validation,
// snapshot cache element resolution, window-guard logic, formatting, tab selection, type-argument parsing and tool
// registration parity with the Windows browser tools. No test touches real browsers, apps or accessibility trees.
#ifndef _WIN32

#include <string>
#include <vector>

#include "posix/browser_common.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
using namespace vc::tools;
using namespace vc::tools::browser;

namespace {
std::string jdump(const json& j) { return j.dump(); }
json obj(std::initializer_list<std::pair<const char*, json>> items) {
    json j = json::object();
    for (auto& kv : items) j[kv.first] = kv.second;
    return j;
}
}  // namespace

TEST(browser_role_tables) {
    // macOS AX roles mirror the Windows UIA control type mapping.
    CHECK(std::string(mac_role_for("AXLink")) == "link");
    CHECK(std::string(mac_role_for("AXButton")) == "button");
    CHECK(std::string(mac_role_for("AXTextField")) == "textbox");
    CHECK(std::string(mac_role_for("AXTextArea")) == "textbox");
    CHECK(std::string(mac_role_for("AXCheckBox")) == "checkbox");
    CHECK(std::string(mac_role_for("AXRadioButton")) == "radio");
    CHECK(std::string(mac_role_for("AXPopUpButton")) == "dropdown");
    CHECK(std::string(mac_role_for("AXComboBox")) == "dropdown");
    CHECK(std::string(mac_role_for("AXMenuItem")) == "menuitem");
    CHECK(std::string(mac_role_for("AXTab")) == "tab");
    CHECK(std::string(mac_role_for("AXStaticText")).empty());
    CHECK(std::string(mac_role_for("AXGroup")).empty());

    // Linux AT-SPI roles (numeric AtspiRole values).
    CHECK(std::string(linux_role_for(88)) == "link");      // LINK
    CHECK(std::string(linux_role_for(43)) == "button");    // PUSH_BUTTON
    CHECK(std::string(linux_role_for(62)) == "button");    // TOGGLE_BUTTON
    CHECK(std::string(linux_role_for(79)) == "textbox");   // ENTRY
    CHECK(std::string(linux_role_for(40)) == "textbox");   // PASSWORD_TEXT
    CHECK(std::string(linux_role_for(7)) == "checkbox");   // CHECK_BOX
    CHECK(std::string(linux_role_for(44)) == "radio");     // RADIO_BUTTON
    CHECK(std::string(linux_role_for(11)) == "dropdown");  // COMBO_BOX
    CHECK(std::string(linux_role_for(35)) == "menuitem");  // MENU_ITEM
    CHECK(std::string(linux_role_for(37)) == "tab");       // PAGE_TAB
    CHECK(std::string(linux_role_for(32)) == "item");      // LIST_ITEM
    CHECK(std::string(linux_role_for(95)).empty());        // DOCUMENT_WEB
    CHECK(std::string(linux_role_for(116)).empty());       // STATIC
    CHECK(linux_role_is_password(40));
    CHECK(!linux_role_is_password(79) && !linux_role_is_password(88));
}

TEST(browser_names_and_address_field) {
    CHECK(is_browser_process_name("chrome.exe"));
    CHECK(is_browser_process_name("Chrome"));
    CHECK(is_browser_process_name("google-chrome"));
    CHECK(is_browser_process_name("firefox"));
    CHECK(is_browser_process_name("firefox-esr"));
    CHECK(is_browser_process_name("msedge.exe"));
    CHECK(is_browser_process_name("brave-browser"));
    CHECK(is_browser_process_name("vivaldi-stable"));
    CHECK(!is_browser_process_name("notepad.exe"));
    CHECK(!is_browser_process_name("explorer"));

    CHECK(is_browser_bundle_id("com.apple.Safari"));
    CHECK(is_browser_bundle_id("com.google.Chrome"));
    CHECK(is_browser_bundle_id("com.microsoft.edgemac"));
    CHECK(is_browser_bundle_id("org.mozilla.firefox"));
    CHECK(is_browser_bundle_id("com.brave.Browser"));
    CHECK(is_browser_bundle_id("company.thebrowser.Browser"));
    CHECK(is_browser_bundle_id("com.operasoftware.Opera"));
    CHECK(is_browser_bundle_id("com.vivaldi.Vivaldi"));
    CHECK(!is_browser_bundle_id("com.google.Chrome.helper"));
    CHECK(!is_browser_bundle_id("com.apple.finder"));

    CHECK(is_browser_app_name("Google Chrome"));
    CHECK(is_browser_app_name("Google Chrome Beta"));
    CHECK(is_browser_app_name("Chromium"));
    CHECK(is_browser_app_name("firefox"));
    CHECK(is_browser_app_name("Firefox ESR"));
    CHECK(is_browser_app_name("Microsoft Edge"));
    CHECK(is_browser_app_name("Brave"));
    CHECK(is_browser_app_name("Safari"));
    CHECK(is_browser_app_name("Vivaldi"));
    CHECK(!is_browser_app_name("Files"));
    CHECK(!is_browser_app_name("gnome-terminal"));
    CHECK(!is_browser_app_name(""));

    CHECK(is_address_field_name("Address and search bar"));
    CHECK(is_address_field_name("Search or enter address"));
    CHECK(is_address_field_name("URL"));
    CHECK(!is_address_field_name("Search the web"));
    CHECK(!is_address_field_name("Email"));
}

TEST(browser_url_validation) {
    std::string err;
    CHECK(normalize_navigate_url("https://example.com", &err) == "https://example.com");
    CHECK(err.empty());
    CHECK(normalize_navigate_url("  http://example.com/a?b=1 ", &err) == "http://example.com/a?b=1");
    CHECK(normalize_navigate_url("example.com", &err) == "https://example.com");
    CHECK(normalize_navigate_url("HTTP://EXAMPLE.COM", &err) == "HTTP://EXAMPLE.COM");

    for (const char* bad : {"javascript:alert(1)", "JAVASCRIPT:alert(1)", "data:text/html,hi", "file:///etc/passwd",
                            "ftp://example.com", "chrome://settings"}) {
        err.clear();
        CHECK(normalize_navigate_url(bad, &err).empty());
        CHECK(err == "only http and https addresses are allowed.");
    }
    // Same as Windows: a scheme without "://" that is not javascript:/data:/file: is treated as a host name.
    CHECK(normalize_navigate_url("about:blank", &err) == "https://about:blank");
    err.clear();
    CHECK(normalize_navigate_url("   ", &err).empty());
    CHECK(err == "no URL.");
}

TEST(browser_element_collection_rules) {
    std::vector<std::string> seen;
    ElementInfo e;
    // Offscreen / tiny elements are dropped when extents are known.
    CHECK(!accept_element(seen, "link", "Home", 0, 0, 2, 10, true, false, &e));
    CHECK(!accept_element(seen, "link", "Home", 0, 0, 10, 2, true, false, &e));
    CHECK(accept_element(seen, "link", "Home", 0, 0, 10, 10, true, false, &e));
    CHECK(e.role == "link" && e.name == "Home");
    // Duplicate role|name|x,y dropped; same name at another position kept.
    CHECK(!accept_element(seen, "link", "Home", 0, 0, 10, 10, true, false, &e));
    CHECK(accept_element(seen, "link", "Home", 50, 0, 10, 10, true, false, &e));
    // Empty names are only accepted for text boxes.
    CHECK(!accept_element(seen, "link", "   ", 0, 0, 0, 0, false, false, &e));
    CHECK(!accept_element(seen, "button", "", 0, 0, 0, 0, false, false, &e));
    CHECK(accept_element(seen, "textbox", "", 10, 10, 100, 20, true, false, &e));
    CHECK(e.name.empty());
    // Long names are trimmed to 87 chars + "...".
    std::string longname(120, 'x');
    CHECK(accept_element(seen, "button", "  " + longname + "  ", 5, 5, 20, 20, true, false, &e));
    CHECK(e.name.size() == 90 && e.name.substr(87) == "...");
    // Password flag carried through.
    CHECK(accept_element(seen, "textbox", "Password", 6, 6, 20, 20, true, true, &e));
    CHECK(e.password);
}

TEST(browser_resolve_by_id_and_text) {
    std::vector<ElementInfo> els;
    ElementInfo a;
    a.role = "link";
    a.name = "Sign in";
    els.push_back(a);
    ElementInfo b;
    b.role = "button";
    b.name = "Submit order";
    els.push_back(b);
    ElementInfo c;
    c.role = "button";
    c.name = "Submit";
    els.push_back(c);

    // Empty cache
    ResolveResult empty = resolve_element({}, obj({{"id", 1}}));
    CHECK(!empty.ok && empty.error == "No snapshot yet: call browser_snapshot first.");

    // By id
    ResolveResult byid = resolve_element(els, obj({{"id", 2}}));
    CHECK(byid.ok && byid.index == 1 && byid.note.empty());
    ResolveResult badid = resolve_element(els, obj({{"id", 9}}));
    CHECK(!badid.ok && badid.error == "No element [9] in the last snapshot.");
    ResolveResult zero = resolve_element(els, obj({{"id", 0}}));
    CHECK(!zero.ok && zero.error == "No element [0] in the last snapshot.");

    // Exact match wins over earlier partial match ("submit" exact -> [3], not [2]).
    ResolveResult exact = resolve_element(els, obj({{"text", "SUBMIT"}}));
    CHECK(exact.ok && exact.index == 2);
    CHECK(exact.note.find("2 elements matched; used [3]") != std::string::npos);

    // Partial match with note.
    ResolveResult partial = resolve_element(els, obj({{"text", "sign"}}));
    CHECK(partial.ok && partial.index == 0 && partial.note.empty());
    ResolveResult order = resolve_element(els, obj({{"target", "order"}}));
    CHECK(order.ok && order.index == 1 && order.note.empty());

    // No match
    ResolveResult none = resolve_element(els, obj({{"text", "zzz"}}));
    CHECK(!none.ok && none.error == "No visible element matches 'zzz'. Call browser_snapshot to see what is on the page.");
    ResolveResult missing = resolve_element(els, obj({}));
    CHECK(!missing.ok && missing.error == "Give the element number (id) from browser_snapshot, or its text.");
}

TEST(browser_auto_snapshot_and_window_guard) {
    // By text without id -> auto snapshot allowed; by id or plain value -> not.
    CHECK(wants_auto_snapshot(obj({{"text", "Sign in"}})));
    CHECK(wants_auto_snapshot(obj({{"target", "Sign in"}})));
    CHECK(!wants_auto_snapshot(obj({{"id", 1}, {"text", "Sign in"}})));
    CHECK(!wants_auto_snapshot(obj({{"text", "   "}})));
    CHECK(!wants_auto_snapshot(obj({{"value", "hello"}})));
    CHECK(!wants_auto_snapshot(json::object()));

    // Different browser window in front blocks the cached element.
    CHECK(window_guard_error("", "").empty());
    CHECK(window_guard_error("win1", "").empty());
    CHECK(window_guard_error("", "win2").empty());
    CHECK(window_guard_error("win1", "win1").empty());
    std::string err = window_guard_error("win1", "win2");
    CHECK(err == "A different browser window is in front than the one in the last snapshot. Call browser_snapshot again.");
}

TEST(browser_type_args_and_formatting) {
    TypeArgs t = parse_type_args(obj({{"value", "hello"}, {"clear", "false"}, {"submit", json(true)}}));
    CHECK(t.error.empty() && t.text == "hello");
    CHECK(!t.has_target && !t.clear && t.submit);

    TypeArgs alias = parse_type_args(obj({{"text_to_type", "abc"}, {"id", 3}}));
    CHECK(alias.error.empty() && alias.text == "abc" && alias.has_target && alias.has_id && alias.id == 3);
    CHECK(alias.clear && !alias.submit);

    TypeArgs bytarget = parse_type_args(obj({{"value", "x"}, {"target", "Search"}}));
    CHECK(bytarget.has_target && !bytarget.has_id);

    TypeArgs notext = parse_type_args(obj({{"value", ""}}));
    CHECK(notext.error == "give the text to type in `value`.");
    TypeArgs toolong = parse_type_args(obj({{"value", std::string(2001, 'a')}}));
    CHECK(toolong.error == "text too long (max 2000 characters).");
    TypeArgs exactly2000 = parse_type_args(obj({{"value", std::string(2000, 'a')}}));
    CHECK(exactly2000.error.empty());

    // Formatting identical to the Windows tool.
    std::vector<ElementInfo> found;
    ElementInfo e;
    e.role = "link";
    e.name = "Docs";
    found.push_back(e);
    ElementInfo e2;
    e2.role = "textbox";
    found.push_back(e2);
    std::string snap = format_snapshot("Test page", "https://example.com/test", found, false, true);
    CHECK(snap == "Page: Test page\nURL: https://example.com/test\n"
                  "Elements (2 shown; use the number with browser_click / browser_type):\n"
                  "[1] link \"Docs\"\n[2] textbox\n");
    std::string snap_nopage = format_snapshot("T", "", found, false, false);
    CHECK(snap_nopage.find("(page content was not exposed separately; the list may include browser buttons)\n") !=
          std::string::npos);
    std::string snap_browser = format_snapshot("T", "", found, true, false);
    CHECK(snap_browser.find("(page content was not exposed separately") == std::string::npos);
    std::string snap_empty = format_snapshot("T", "", {}, false, true);
    CHECK(snap_empty == "Page: T\nNo visible interactive elements found. The page may still be loading, or the browser "
                        "has not exposed its accessibility tree yet; try again in a moment.");
    CHECK(clip_text(std::string(10, 'a'), 5) == "aaaaa...");
    CHECK(clip_text("abc", 5) == "abc");

    CHECK(element_label("button", "Go") == "button 'Go'");
    CHECK(click_result("link", "Home", " (2 elements matched; used [1])") ==
          "Clicked link 'Home' (2 elements matched; used [1])");
    CHECK(type_result(5, "textbox 'Name'", false) == "Typed 5 characters into textbox 'Name'");
    CHECK(type_result(5, "the focused field", true) == "Typed 5 characters into the focused field and pressed Enter");
    CHECK(navigate_result("https://example.com") ==
          "Navigating to https://example.com. Call browser_snapshot to see the page.");
    CHECK(std::string(key_action_name(KeyAction::AddressBar)) == "address_bar");
}

TEST(browser_tabs_selection_and_formatting) {
    std::vector<TabInfo> tabs = {{"Example Domain", true}, {"GitHub - project", false}, {"News", false}};
    std::string lines = format_tab_lines(tabs);
    CHECK(lines == "[1] \"Example Domain\" (active)\n[2] \"GitHub - project\"\n[3] \"News\"\n");

    CHECK(pick_tab(tabs, obj({{"action", "switch"}, {"id", 2}})) == 1);
    CHECK(pick_tab(tabs, obj({{"action", "switch"}, {"id", 9}})) == 8);  // out of range -> caller reports no match
    CHECK(pick_tab(tabs, obj({{"action", "switch"}, {"target", "github"}})) == 1);
    CHECK(pick_tab(tabs, obj({{"action", "switch"}, {"target", "zzz"}})) == -1);
    CHECK(pick_tab(tabs, obj({{"action", "switch"}})) == -1);

    // Argument helpers are tolerant of stringified values.
    CHECK(arg_bool(obj({{"submit", "true"}}), "submit", false));
    CHECK(!arg_bool(obj({{"submit", "false"}}), "submit", true));
    CHECK(arg_bool(obj({}), "submit", true));
    CHECK(arg_int_clamped(obj({{"max", 500}}), "max", 60, 5, 150) == 150);
    CHECK(arg_int_clamped(obj({{"max", 1}}), "max", 60, 5, 150) == 5);
    CHECK(arg_int_clamped(obj({{"max", "25"}}), "max", 60, 5, 150) == 25);
    CHECK(arg_int_clamped(obj({}), "max", 60, 5, 150) == 60);
    CHECK(arg_int_clamped(obj({{"max_chars", 50}}), "max_chars", 3000, 200, 10000) == 200);
    CHECK(arg_int_clamped(obj({{"max_chars", 99999}}), "max_chars", 3000, 200, 10000) == 10000);
}

TEST(browser_tools_registered_like_windows) {
    Registry reg;
    register_browser_tools_unix(reg);
    const char* names[] = {"browser_snapshot", "browser_click", "browser_type",
                           "browser_navigate", "browser_get_text", "browser_tabs"};
    for (auto* n : names) {
        auto* t = reg.find(n);
        CHECK(t != nullptr);
        if (t) CHECK(t->tier == Tier::Moderate);
    }
    CHECK(reg.size() == 6);

    auto params = [&](const char* n) { return reg.find(n)->parameters; };
    CHECK(jdump(params("browser_snapshot")) ==
          jdump(schema_object({{"scope", prop_enum("page = the web page (default); browser = also tabs and toolbar buttons", {"page", "browser"})},
                               {"max", prop_int("Maximum number of elements (default 60)")}})));
    CHECK(jdump(params("browser_click")) ==
          jdump(schema_object({{"id", prop_int("Element number from browser_snapshot")},
                               {"text", prop_string("Visible text of the element (alternative to id)")}})));
    CHECK(jdump(params("browser_type")) ==
          jdump(schema_object({{"value", prop_string("The text to type")},
                               {"id", prop_int("Text box number from browser_snapshot")},
                               {"target", prop_string("Text box label (alternative to id)")},
                               {"submit", prop_enum("Press Enter afterwards (true/false)", {"true", "false"})},
                               {"clear", prop_enum("Replace existing text (default true)", {"true", "false"})}},
                              {"value"})));
    CHECK(jdump(params("browser_navigate")) ==
          jdump(schema_object({{"url", prop_string("Address, e.g. https://example.com or example.com")}}, {"url"})));
    CHECK(jdump(params("browser_get_text")) ==
          jdump(schema_object({{"max_chars", prop_int("Maximum characters to return (default 3000, max 10000)")}})));
    CHECK(jdump(params("browser_tabs")) ==
          jdump(schema_object({{"action", prop_enum("What to do", {"list", "switch", "new", "close"})},
                               {"id", prop_int("Tab number from the list (for switch)")},
                               {"target", prop_string("Part of the tab title (for switch)")}},
                              {"action"})));
    // Descriptions carried over verbatim start with the same prefix as Windows.
    CHECK(reg.find("browser_snapshot")->description.rfind("List the visible interactive elements", 0) == 0);
    CHECK(reg.find("browser_type")->description.find("Never works on password fields.") != std::string::npos);
}

#endif  // !_WIN32
