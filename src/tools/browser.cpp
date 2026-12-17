// Browser control through Windows UI Automation: works with the user's real Chrome / Edge / Firefox / Brave window,
// no extension or debug port needed. The assistant first calls browser_snapshot to get a numbered list of the visible
// interactive elements, then browser_click / browser_type with those numbers.
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <mutex>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "util.h"

using Microsoft::WRL::ComPtr;

namespace vc::tools {
namespace {

const char* kBrowserProcesses[] = {"chrome.exe", "msedge.exe", "firefox.exe", "brave.exe", "opera.exe", "vivaldi.exe", "arc.exe", "chromium.exe"};

bool is_browser_process(const std::string& p) {
    std::string l = to_lower(p);
    for (auto n : kBrowserProcesses) if (l == n) return true;
    return false;
}

struct CoScope {
    bool ok;
    CoScope() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~CoScope() { if (ok) CoUninitialize(); }
};

ComPtr<IUIAutomation> automation() {
    ComPtr<IUIAutomation> ua;
    CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ua));
    return ua;
}

VARIANT vint(int v) {
    VARIANT x;
    VariantInit(&x);
    x.vt = VT_I4;
    x.lVal = v;
    return x;
}

std::string take_bstr(BSTR b) {
    if (!b) return {};
    std::string s = narrow(std::wstring(b, SysStringLen(b)));
    SysFreeString(b);
    return s;
}

ComPtr<IUIAutomationCondition> type_cond(IUIAutomation* ua, CONTROLTYPEID t) {
    ComPtr<IUIAutomationCondition> c;
    ua->CreatePropertyCondition(UIA_ControlTypePropertyId, vint((int)t), &c);
    return c;
}

// ---- element cache from the latest snapshot ---------------------------------------------------------------
struct Cached {
    ComPtr<IUIAutomationElement> el;
    std::string role, name;
};
std::mutex g_mu;
std::vector<Cached> g_elements;
HWND g_window = nullptr;

const char* role_of(CONTROLTYPEID t) {
    switch (t) {
    case UIA_HyperlinkControlTypeId: return "link";
    case UIA_ButtonControlTypeId: case UIA_SplitButtonControlTypeId: return "button";
    case UIA_EditControlTypeId: return "textbox";
    case UIA_CheckBoxControlTypeId: return "checkbox";
    case UIA_RadioButtonControlTypeId: return "radio";
    case UIA_ComboBoxControlTypeId: return "dropdown";
    case UIA_MenuItemControlTypeId: return "menuitem";
    case UIA_TabItemControlTypeId: return "tab";
    case UIA_ListItemControlTypeId: return "item";
    default: return "element";
    }
}

// The browser window to act on: the foreground window if it is a browser, otherwise the topmost browser window.
HWND browser_window(std::string* err) {
    HWND fg = GetForegroundWindow();
    if (fg && is_browser_process(process_name_of(fg))) return fg;
    for (auto& w : list_top_windows())
        if (is_browser_process(w.process)) {
            force_foreground(w.hwnd);
            Sleep(250);
            return w.hwnd;
        }
    if (err) *err = "No browser window is open. Open one first (open_url or open_app).";
    return nullptr;
}

ComPtr<IUIAutomationElement> find_document(IUIAutomation* ua, IUIAutomationElement* window) {
    ComPtr<IUIAutomationElement> doc;
    auto cond = type_cond(ua, UIA_DocumentControlTypeId);
    if (cond) window->FindFirst(TreeScope_Descendants, cond.Get(), &doc);
    return doc;
}

struct Found {
    ComPtr<IUIAutomationElement> el;
    std::string role, name;
};

// Visible interactive elements under `root` (document order, which is top-to-bottom on a page).
std::vector<Found> collect(IUIAutomation* ua, IUIAutomationElement* root, size_t max, bool include_tabs) {
    std::vector<Found> out;
    ComPtr<IUIAutomationCondition> cond;
    CONTROLTYPEID types[] = {UIA_HyperlinkControlTypeId, UIA_ButtonControlTypeId, UIA_EditControlTypeId, UIA_CheckBoxControlTypeId,
                             UIA_RadioButtonControlTypeId, UIA_ComboBoxControlTypeId, UIA_MenuItemControlTypeId, UIA_SplitButtonControlTypeId,
                             UIA_TabItemControlTypeId, UIA_ListItemControlTypeId};
    for (auto t : types) {
        if (!include_tabs && t == UIA_TabItemControlTypeId) continue;
        auto c = type_cond(ua, t);
        if (!c) continue;
        if (!cond) cond = c;
        else {
            ComPtr<IUIAutomationCondition> o;
            if (SUCCEEDED(ua->CreateOrCondition(cond.Get(), c.Get(), &o))) cond = o;
        }
    }
    ComPtr<IUIAutomationCacheRequest> cr;
    ua->CreateCacheRequest(&cr);
    cr->AddProperty(UIA_NamePropertyId);
    cr->AddProperty(UIA_ControlTypePropertyId);
    cr->AddProperty(UIA_BoundingRectanglePropertyId);
    cr->AddProperty(UIA_IsOffscreenPropertyId);
    ComPtr<IUIAutomationElementArray> arr;
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, cond.Get(), cr.Get(), &arr)) || !arr) return out;
    int n = 0;
    arr->get_Length(&n);
    std::vector<std::string> seen;
    for (int i = 0; i < n && out.size() < max; ++i) {
        ComPtr<IUIAutomationElement> e;
        if (FAILED(arr->GetElement(i, &e)) || !e) continue;
        BOOL off = FALSE;
        e->get_CachedIsOffscreen(&off);
        if (off) continue;
        RECT r{};
        e->get_CachedBoundingRectangle(&r);
        if (r.right - r.left < 3 || r.bottom - r.top < 3) continue;
        CONTROLTYPEID t = 0;
        e->get_CachedControlType(&t);
        BSTR nb = nullptr;
        e->get_CachedName(&nb);
        std::string name = trim(take_bstr(nb));
        if (name.empty() && t != UIA_EditControlTypeId) continue;
        if (name.size() > 90) name = name.substr(0, 87) + "...";
        std::string key = std::string(role_of(t)) + "|" + name + "|" + std::to_string(r.left) + "," + std::to_string(r.top);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        out.push_back({e, role_of(t), name});
    }
    return out;
}

std::string address_bar_url(IUIAutomation* ua, IUIAutomationElement* window) {
    auto cond = type_cond(ua, UIA_EditControlTypeId);
    ComPtr<IUIAutomationElementArray> arr;
    if (!cond || FAILED(window->FindAll(TreeScope_Descendants, cond.Get(), &arr)) || !arr) return {};
    int n = 0;
    arr->get_Length(&n);
    for (int i = 0; i < n && i < 40; ++i) {
        ComPtr<IUIAutomationElement> e;
        if (FAILED(arr->GetElement(i, &e)) || !e) continue;
        BSTR nb = nullptr;
        e->get_CurrentName(&nb);
        std::string name = to_lower(take_bstr(nb));
        if (name.find("address") == std::string::npos && name.find("url") == std::string::npos) continue;
        ComPtr<IUIAutomationValuePattern> vp;
        if (SUCCEEDED(e->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&vp))) && vp) {
            BSTR vb = nullptr;
            vp->get_CurrentValue(&vb);
            return take_bstr(vb);
        }
    }
    return {};
}

// ---- input helpers ------------------------------------------------------------------------------------------
void key_event(WORD vk, bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(in));
}

void key_combo(WORD mod, WORD key) {
    key_event(mod, true);
    key_event(key, true);
    key_event(key, false);
    key_event(mod, false);
}

void send_text(const std::wstring& w) {
    std::vector<INPUT> batch;
    auto flush = [&] {
        if (!batch.empty()) { SendInput((UINT)batch.size(), batch.data(), sizeof(INPUT)); batch.clear(); Sleep(10); }
    };
    for (wchar_t c : w) {
        if (c == L'\r') continue;
        INPUT d{}, u{};
        d.type = u.type = INPUT_KEYBOARD;
        if (c == L'\n') {
            d.ki.wVk = u.ki.wVk = VK_RETURN;
            u.ki.dwFlags = KEYEVENTF_KEYUP;
        } else {
            d.ki.wScan = u.ki.wScan = c;
            d.ki.dwFlags = KEYEVENTF_UNICODE;
            u.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        }
        batch.push_back(d);
        batch.push_back(u);
        if (batch.size() >= 60) flush();
    }
    flush();
}

void mouse_click_at(int x, int y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT in[3] = {};
    for (auto& i : in) i.type = INPUT_MOUSE;
    in[0].mi.dx = (LONG)((x - vx) * 65535.0 / std::max(1, vw - 1));
    in[0].mi.dy = (LONG)((y - vy) * 65535.0 / std::max(1, vh - 1));
    in[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    in[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &in[0], sizeof(INPUT));
    Sleep(40);
    SendInput(2, &in[1], sizeof(INPUT));
}

// Activates an element: UIA patterns first (they work even when the element is partly covered), real mouse click as fallback.
bool activate(IUIAutomationElement* el, const std::string& role, HWND window) {
    ComPtr<IUIAutomationScrollItemPattern> sp;
    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ScrollItemPatternId, IID_PPV_ARGS(&sp))) && sp) sp->ScrollIntoView();

    if (role == "checkbox") {
        ComPtr<IUIAutomationTogglePattern> tp;
        if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&tp))) && tp && SUCCEEDED(tp->Toggle())) return true;
    } else if (role == "dropdown") {
        ComPtr<IUIAutomationExpandCollapsePattern> ep;
        if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ExpandCollapsePatternId, IID_PPV_ARGS(&ep))) && ep && SUCCEEDED(ep->Expand())) return true;
    } else if (role == "radio" || role == "tab" || role == "item") {
        ComPtr<IUIAutomationSelectionItemPattern> sip;
        if (SUCCEEDED(el->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&sip))) && sip && SUCCEEDED(sip->Select())) return true;
    }
    ComPtr<IUIAutomationInvokePattern> ip;
    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&ip))) && ip && SUCCEEDED(ip->Invoke())) return true;

    RECT r{};
    if (FAILED(el->get_CurrentBoundingRectangle(&r)) || r.right - r.left < 2) return false;
    if (window) force_foreground(window);
    Sleep(80);
    mouse_click_at((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    return true;
}

// Resolves `id` (number from the last snapshot) or `text` (case-insensitive name match) to a cached element.
bool resolve(const json& a, Cached* out, std::string* err, std::string* note) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_elements.empty()) { *err = "No snapshot yet: call browser_snapshot first."; return false; }
    if (a.contains("id") && a["id"].is_number()) {
        int id = a["id"].get<int>();
        if (id < 1 || id > (int)g_elements.size()) { *err = "No element [" + std::to_string(id) + "] in the last snapshot."; return false; }
        *out = g_elements[id - 1];
    } else {
        std::string q = to_lower(trim(a.value("text", a.value("target", ""))));
        if (q.empty()) { *err = "Give the element number (id) from browser_snapshot, or its text."; return false; }
        int exact = -1, partial = -1, matches = 0;
        for (size_t i = 0; i < g_elements.size(); ++i) {
            std::string n = to_lower(g_elements[i].name);
            if (n == q && exact < 0) exact = (int)i;
            if (n.find(q) != std::string::npos) { ++matches; if (partial < 0) partial = (int)i; }
        }
        int pick = exact >= 0 ? exact : partial;
        if (pick < 0) { *err = "No visible element matches '" + q + "'. Call browser_snapshot to see what is on the page."; return false; }
        *out = g_elements[pick];
        if (matches > 1 && note) *note = " (" + std::to_string(matches) + " elements matched; used [" + std::to_string(pick + 1) + "])";
    }
    HWND fg = GetForegroundWindow();
    if (fg && fg != g_window && is_browser_process(process_name_of(fg))) {
        *err = "A different browser window is in front than the one in the last snapshot. Call browser_snapshot again.";
        return false;
    }
    // The page may have changed since the snapshot: make sure the element is still alive.
    int pid = 0;
    if (!out->el || FAILED(out->el->get_CurrentProcessId(&pid))) { *err = "That element is gone (the page changed). Call browser_snapshot again."; return false; }
    return true;
}

std::string label(const Cached& c) { return c.role + " '" + c.name + "'"; }

// ---- tools ----------------------------------------------------------------------------------------------------
std::string do_snapshot(const json& a);

// Clicking or typing by text works without a prior snapshot: take one when the cache is empty.
void ensure_snapshot_for_text(const json& a) {
    bool by_text = !trim(a.value("text", a.value("target", ""))).empty() && !(a.contains("id") && a["id"].is_number());
    if (!by_text) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_elements.empty()) return;
    }
    do_snapshot(json::object());
}

std::string do_snapshot(const json& a) {
    CoScope co;
    auto ua = automation();
    if (!ua) return "Error: UI Automation is not available.";
    std::string err;
    HWND win = browser_window(&err);
    if (!win) return "Error: " + err;
    ComPtr<IUIAutomationElement> window;
    if (FAILED(ua->ElementFromHandle(win, &window)) || !window) return "Error: cannot read the browser window.";

    bool whole = a.value("scope", "page") == "browser";
    size_t max = (size_t)std::clamp(a.value("max", 60), 5, 150);
    std::vector<Found> found;
    bool page_scoped = false;
    for (int attempt = 0; attempt < 4 && found.empty(); ++attempt) {
        if (attempt) Sleep(700);  // Chromium builds its accessibility tree lazily on the first request
        ComPtr<IUIAutomationElement> root = window;
        if (!whole) {
            ComPtr<IUIAutomationElement> doc = find_document(ua.Get(), window.Get());
            if (!doc && attempt < 3) continue;  // keep waiting for the page document
            if (doc) { root = doc; page_scoped = true; }
        }
        found = collect(ua.Get(), root.Get(), max, whole);
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_elements.clear();
        g_window = win;
        for (auto& f : found) g_elements.push_back({f.el, f.role, f.name});
    }
    std::string out = "Page: " + clip(window_title(win), 120) + "\n";
    std::string url = address_bar_url(ua.Get(), window.Get());
    if (!url.empty()) out += "URL: " + clip(url, 200) + "\n";
    if (found.empty())
        return out + "No visible interactive elements found. The page may still be loading, or the browser has not exposed its accessibility tree yet; try again in a moment.";
    if (!whole && !page_scoped) out += "(page content was not exposed separately; the list may include browser buttons)\n";
    out += "Elements (" + std::to_string(found.size()) + " shown; use the number with browser_click / browser_type):\n";
    int i = 1;
    for (auto& f : found) {
        out += "[" + std::to_string(i++) + "] " + f.role;
        if (!f.name.empty()) out += " \"" + f.name + "\"";
        out += "\n";
    }
    return out;
}

std::string do_click(const json& a) {
    CoScope co;
    ensure_snapshot_for_text(a);
    Cached c;
    std::string err, note;
    if (!resolve(a, &c, &err, &note)) return "Error: " + err;
    if (!activate(c.el.Get(), c.role, g_window)) return "Error: could not click " + label(c);
    Sleep(450);
    return "Clicked " + label(c) + note;
}

std::string do_type(const json& a) {
    CoScope co;
    std::string text = a.value("text_to_type", a.value("value", ""));
    if (text.empty()) return "Error: give the text to type in `value`.";
    if (text.size() > 2000) return "Error: text too long (max 2000 characters).";
    bool has_target = (a.contains("id") && a["id"].is_number()) || !trim(a.value("target", "")).empty();
    std::string what = "the focused field";
    if (has_target) {
        ensure_snapshot_for_text(a);
        Cached c;
        std::string err, note;
        json q = a;
        if (!resolve(q, &c, &err, &note)) return "Error: " + err;
        BOOL pw = FALSE;
        c.el->get_CurrentIsPassword(&pw);
        if (pw) return "Error: refusing to type into a password field. Ask the user to type it themselves.";
        if (FAILED(c.el->SetFocus())) activate(c.el.Get(), c.role, g_window);
        Sleep(120);
        what = label(c) + note;
    }
    if (a.value("clear", true)) { key_combo(VK_CONTROL, 'A'); Sleep(40); }
    send_text(widen(text));
    if (a.value("submit", false)) { Sleep(80); key_event(VK_RETURN, true); key_event(VK_RETURN, false); Sleep(500); }
    return "Typed " + std::to_string(text.size()) + " characters into " + what + (a.value("submit", false) ? " and pressed Enter" : "");
}

std::string do_navigate(const json& a) {
    CoScope co;
    std::string url = trim(a.value("url", ""));
    if (url.empty()) return "Error: no URL.";
    std::string lower = to_lower(url);
    if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
        if (lower.find("://") != std::string::npos || lower.rfind("javascript:", 0) == 0 || lower.rfind("data:", 0) == 0 || lower.rfind("file:", 0) == 0)
            return "Error: only http and https addresses are allowed.";
        url = "https://" + url;
    }
    std::string err;
    HWND win = browser_window(&err);
    if (!win) return "Error: " + err;
    force_foreground(win);
    Sleep(150);
    key_combo(VK_CONTROL, 'L');
    Sleep(150);
    key_combo(VK_CONTROL, 'A');
    send_text(widen(url));
    Sleep(80);
    key_event(VK_RETURN, true);
    key_event(VK_RETURN, false);
    Sleep(1500);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_elements.clear();  // the old page's elements are no longer valid
    }
    return "Navigating to " + url + ". Call browser_snapshot to see the page.";
}

std::string do_get_text(const json& a) {
    CoScope co;
    auto ua = automation();
    if (!ua) return "Error: UI Automation is not available.";
    std::string err;
    HWND win = browser_window(&err);
    if (!win) return "Error: " + err;
    ComPtr<IUIAutomationElement> window;
    if (FAILED(ua->ElementFromHandle(win, &window)) || !window) return "Error: cannot read the browser window.";
    int max = std::clamp(a.value("max_chars", 3000), 200, 10000);
    ComPtr<IUIAutomationElement> doc = find_document(ua.Get(), window.Get());
    if (!doc) return "Error: no page content found.";

    std::string text;
    ComPtr<IUIAutomationTextPattern> tp;
    if (SUCCEEDED(doc->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&tp))) && tp) {
        ComPtr<IUIAutomationTextRange> range;
        if (SUCCEEDED(tp->get_DocumentRange(&range)) && range) {
            BSTR b = nullptr;
            if (SUCCEEDED(range->GetText(max, &b))) text = trim(take_bstr(b));
        }
    }
    if (text.empty()) {  // fall back to the names of the text/heading elements
        auto cond = type_cond(ua.Get(), UIA_TextControlTypeId);
        ComPtr<IUIAutomationElementArray> arr;
        if (cond && SUCCEEDED(doc->FindAll(TreeScope_Descendants, cond.Get(), &arr)) && arr) {
            int n = 0;
            arr->get_Length(&n);
            for (int i = 0; i < n && (int)text.size() < max; ++i) {
                ComPtr<IUIAutomationElement> e;
                if (FAILED(arr->GetElement(i, &e)) || !e) continue;
                BOOL off = FALSE;
                e->get_CurrentIsOffscreen(&off);
                if (off) continue;
                BSTR nb = nullptr;
                e->get_CurrentName(&nb);
                std::string s = trim(take_bstr(nb));
                if (!s.empty()) text += s + "\n";
            }
        }
    }
    if (text.empty()) return "The page has no readable text yet (it may still be loading).";
    return clip(text, (size_t)max);
}

std::string do_tabs(const json& a) {
    CoScope co;
    std::string action = a.value("action", "list");
    std::string err;
    HWND win = browser_window(&err);
    if (!win) return "Error: " + err;
    if (action == "new") { key_combo(VK_CONTROL, 'T'); Sleep(400); return "Opened a new tab."; }
    if (action == "close") { key_combo(VK_CONTROL, 'W'); Sleep(300); return "Closed the current tab."; }

    auto ua = automation();
    if (!ua) return "Error: UI Automation is not available.";
    ComPtr<IUIAutomationElement> window;
    if (FAILED(ua->ElementFromHandle(win, &window)) || !window) return "Error: cannot read the browser window.";
    auto cond = type_cond(ua.Get(), UIA_TabItemControlTypeId);
    ComPtr<IUIAutomationElementArray> arr;
    if (!cond || FAILED(window->FindAll(TreeScope_Descendants, cond.Get(), &arr)) || !arr) return "Error: no tabs found.";
    int n = 0;
    arr->get_Length(&n);
    std::vector<Cached> tabs;
    std::string out;
    for (int i = 0; i < n && i < 40; ++i) {
        ComPtr<IUIAutomationElement> e;
        if (FAILED(arr->GetElement(i, &e)) || !e) continue;
        BSTR nb = nullptr;
        e->get_CurrentName(&nb);
        std::string name = trim(take_bstr(nb));
        if (name.empty()) continue;
        bool selected = false;
        ComPtr<IUIAutomationSelectionItemPattern> sp;
        if (SUCCEEDED(e->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&sp))) && sp) {
            BOOL s = FALSE;
            sp->get_CurrentIsSelected(&s);
            selected = s != FALSE;
        }
        tabs.push_back({e, "tab", name});
        out += "[" + std::to_string(tabs.size()) + "] \"" + clip(name, 80) + "\"" + (selected ? " (active)" : "") + "\n";
    }
    if (tabs.empty()) return "No tabs found.";
    if (action == "list") return "Tabs:\n" + out;
    if (action == "switch") {
        int pick = -1;
        if (a.contains("id") && a["id"].is_number()) pick = a["id"].get<int>() - 1;
        else {
            std::string q = to_lower(trim(a.value("target", "")));
            for (size_t i = 0; i < tabs.size() && pick < 0 && !q.empty(); ++i)
                if (to_lower(tabs[i].name).find(q) != std::string::npos) pick = (int)i;
        }
        if (pick < 0 || pick >= (int)tabs.size()) return "Error: no matching tab. Tabs:\n" + out;
        if (!activate(tabs[pick].el.Get(), "tab", win)) return "Error: could not switch to that tab.";
        Sleep(300);
        std::lock_guard<std::mutex> lk(g_mu);
        g_elements.clear();
        return "Switched to tab \"" + clip(tabs[pick].name, 80) + "\".";
    }
    return "Error: unknown action '" + action + "'.";
}

}  // namespace

void register_browser_tools(Registry& r) {
    r.add({"browser_snapshot",
           "List the visible interactive elements (links, buttons, text boxes, checkboxes...) of the page in the user's web browser, "
           "each with a number. ALWAYS call this before browser_click or browser_type so you know the element numbers. "
           "Also reports the page title and URL.",
           schema_object({{"scope", prop_enum("page = the web page (default); browser = also tabs and toolbar buttons", {"page", "browser"})},
                          {"max", prop_int("Maximum number of elements (default 60)")}}),
           Tier::Moderate, [](const json& a) { return do_snapshot(a); }, nullptr});

    r.add({"browser_click",
           "Click an element on the web page in the user's browser. Use the element number (id) from the latest browser_snapshot, "
           "or the element's visible text.",
           schema_object({{"id", prop_int("Element number from browser_snapshot")}, {"text", prop_string("Visible text of the element (alternative to id)")}}),
           Tier::Moderate, [](const json& a) { return do_click(a); }, nullptr});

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
                   if (b.contains(k) && b[k].is_string()) b[k] = (b[k].get<std::string>() == "true");
               return do_type(b);
           },
           nullptr});

    r.add({"browser_navigate", "Go to a web address in the current browser tab (http/https).",
           schema_object({{"url", prop_string("Address, e.g. https://example.com or example.com")}}, {"url"}), Tier::Moderate,
           [](const json& a) { return do_navigate(a); }, nullptr});

    r.add({"browser_get_text", "Read the visible text of the current web page (for summarising or finding information).",
           schema_object({{"max_chars", prop_int("Maximum characters to return (default 3000, max 10000)")}}), Tier::Moderate,
           [](const json& a) { return do_get_text(a); }, nullptr});

    r.add({"browser_tabs", "List, switch, open or close browser tabs.",
           schema_object({{"action", prop_enum("What to do", {"list", "switch", "new", "close"})},
                          {"id", prop_int("Tab number from the list (for switch)")},
                          {"target", prop_string("Part of the tab title (for switch)")}},
                         {"action"}),
           Tier::Moderate, [](const json& a) { return do_tabs(a); }, nullptr});
}

}  // namespace vc::tools
