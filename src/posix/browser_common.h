#pragma once
// Shared pure logic for the macOS/Linux browser tools (A12 browser-unix): element cache/resolution, snapshot and
// tab formatting, URL validation, browser/role name matching, password/type request parsing. Mirrors the Windows
// implementation in src/tools/browser.cpp (same messages, schemas and safety rules) so it can be unit-tested
// headlessly without a browser or accessibility tree.
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <string>
#include <vector>

#include "tools/registry.h"

namespace vc::tools::browser {

using nlohmann::json;

// One interactive element from the latest snapshot.
struct ElementInfo {
    std::string role, name;  // role: link/button/textbox/checkbox/radio/dropdown/menuitem/tab/item
    int x = 0, y = 0, w = 0, h = 0;  // screen coordinates (top-left origin)
    bool password = false;
};

// Per-platform snapshot cache: platform-specific element references kept in sync with `info`.
template <class Ref>
struct SnapshotCache {
    mutable std::mutex mu;
    std::string window_token;  // opaque identity of the snapshotted browser window
    std::vector<Ref> refs;
    std::vector<ElementInfo> info;

    bool empty() const {
        std::lock_guard<std::mutex> lk(mu);
        return info.empty();
    }
    void clear() {
        std::lock_guard<std::mutex> lk(mu);
        refs.clear();
        info.clear();
    }
    std::string token() const {
        std::lock_guard<std::mutex> lk(mu);
        return window_token;
    }
};

// ---- URL validation (browser_navigate) ----------------------------------------------------------------------------
// Returns the normalized URL, or "" and sets *err (without the "Error: " prefix) to the Windows message.
std::string normalize_navigate_url(const std::string& input, std::string* err);

// ---- browser names ------------------------------------------------------------------------------------------------
// Process names (Windows-style, e.g. "chrome.exe") / bundle ids (macOS) / AT-SPI app names (Linux).
bool is_browser_process_name(const std::string& process);
bool is_browser_bundle_id(const std::string& bundle_id);
bool is_browser_app_name(const std::string& app_name);

// ---- role mapping tables ------------------------------------------------------------------------------------------
// macOS AX role -> canonical role ("" when not an interactive element collected by browser_snapshot).
const char* mac_role_for(const std::string& ax_role);
// Linux AT-SPI numeric role -> canonical role ("" when not collected).
const char* linux_role_for(uint32_t atspi_role);
// AT-SPI role value for a password field (ROLE_PASSWORD_TEXT = 40).
bool linux_role_is_password(uint32_t atspi_role);
// True when the lower-cased accessible name looks like the browser address bar (Windows checks "address"/"url").
bool is_address_field_name(const std::string& name);

// ---- element collection / cache -----------------------------------------------------------------------------------
// Windows-compatible filter: size >= 3x3 (when the platform reports extents), empty names dropped except for text
// boxes, names longer than 90 chars truncated to 87 + "...", duplicates (role|name|x,y) dropped.
bool accept_element(std::vector<std::string>& seen, const std::string& role, const std::string& raw_name, int x, int y,
                    int w, int h, bool has_extents, bool password, ElementInfo* out);
std::string element_dedupe_key(const std::string& role, const std::string& name, int x, int y);

struct ResolveResult {
    bool ok = false;
    size_t index = 0;
    std::string error;  // without "Error: " prefix
    std::string note;   // e.g. " (2 elements matched; used [1])"
};
// Resolves `id` (number from the last snapshot) or `text`/`target` (case-insensitive name match) like the Windows
// resolve(). Window-guard and liveness checks are done by the platform after this succeeds.
ResolveResult resolve_element(const std::vector<ElementInfo>& elements, const json& args);

// Clicking/typing by text works without a prior snapshot: true when the call targets by text (no numeric id).
bool wants_auto_snapshot(const json& args);

// Guard against acting on a page when a different browser window came to the front since the snapshot.
std::string window_guard_error(const std::string& snapshot_window, const std::string& front_browser);

constexpr const char* kErrNoSnapshot = "No snapshot yet: call browser_snapshot first.";
constexpr const char* kErrNoBrowser = "No browser window is open. Open one first (open_url or open_app).";
constexpr const char* kErrElementGone = "That element is gone (the page changed). Call browser_snapshot again.";
constexpr const char* kErrPassword = "refusing to type into a password field. Ask the user to type it themselves.";

// ---- argument helpers (tolerant of stringified booleans/numbers like the Windows registry wrapper) ----------------
bool arg_bool(const json& args, const char* key, bool def);
int arg_int_clamped(const json& args, const char* key, int def, int lo, int hi);
std::string arg_string(const json& args, std::initializer_list<const char*> keys, const std::string& def = {});

struct TypeArgs {
    std::string text;
    bool has_id = false;
    int id = 0;
    std::string target;
    bool has_target = false;
    bool clear = true;
    bool submit = false;
    std::string error;  // without "Error: " prefix (empty text / text too long)
};
TypeArgs parse_type_args(const json& args);

// ---- formatting (identical to the Windows tool) ------------------------------------------------------------------
std::string clip_text(const std::string& s, size_t n);  // substr(0, n) + "..." when longer
std::string element_label(const std::string& role, const std::string& name);
std::string format_snapshot(const std::string& title, const std::string& url, const std::vector<ElementInfo>& found,
                            bool whole, bool page_scoped);
std::string click_result(const std::string& role, const std::string& name, const std::string& note);
std::string type_result(size_t chars, const std::string& what, bool submit);
std::string navigate_result(const std::string& url);

struct TabInfo {
    std::string name;
    bool selected = false;
};
std::string format_tab_lines(const std::vector<TabInfo>& tabs, size_t limit = 40);
// 0-based index picked by "id" (number) or "target" (case-insensitive substring of the tab title); -1 if none.
int pick_tab(const std::vector<TabInfo>& tabs, const json& args);

// Typing/keyboard helper contract implemented per platform (CGEvent on macOS, XTest/xdotool + EditableText on Linux).
// Canonical key actions used by the browser tools.
enum class KeyAction { SelectAll, AddressBar, NewTab, CloseTab, Enter };
const char* key_action_name(KeyAction a);

// Platform entry points implemented in src/mac/browser_mac.mm and src/linux/browser_linux.cpp.
std::string browser_snapshot_impl(const json& args);
std::string browser_click_impl(const json& args);
std::string browser_type_impl(const json& args);
std::string browser_navigate_impl(const json& args);
std::string browser_get_text_impl(const json& args);
std::string browser_tabs_impl(const json& args);

}  // namespace vc::tools::browser
