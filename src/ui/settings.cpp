#include "ui/settings.h"

#include <commctrl.h>

#include <memory>
#include <thread>

#include "agent/providers/model_manager.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "util.h"

namespace vc {
namespace {

enum : int {
    ID_PROVIDER = 100, ID_BASEURL, ID_APIKEY, ID_MODEL, ID_TEST, ID_TESTSTATUS,
    ID_TIER = 120, ID_DOWNLOAD, ID_DLPROGRESS, ID_DLSTATUS, ID_DLCANCEL,
    ID_PTT = 140, ID_CORNER, ID_TTS, ID_AUTOSTART, ID_SUPPRESS, ID_BACKEND, ID_UPDATE, ID_BACKENDINFO,
    ID_SAVE = IDOK,
};

const char* kProviderIds[] = {"ollama", "openai", "anthropic", "gemini", "groq", "openrouter", "custom"};
const wchar_t* kProviderLabels[] = {L"Ollama (local, free, private)", L"OpenAI", L"Anthropic (Claude)",
                                    L"Google Gemini (free tier)", L"Groq (free tier, fast)", L"OpenRouter", L"Custom OpenAI-compatible"};
constexpr int kProviderCount = 7;

struct DlState {
    std::atomic<bool> cancel{false};
};

class Window {
public:
    Window(HINSTANCE inst, Config cfg, HardwareInfo hw, bool first, std::function<void(const Config&)> on_save)
        : inst_(inst), cfg_(std::move(cfg)), hw_(std::move(hw)), first_(first), on_save_(std::move(on_save)) {}
    bool create();
    HWND hwnd() const { return hwnd_; }
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static Window* instance;

private:
    int S(int v) const { return MulDiv(v, (int)dpi_, 96); }
    HWND mk(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0);
    HWND label(const wchar_t* text, int x, int y, int w);
    void build();
    void on_command(int id, int code);
    void on_provider_changed(bool user);
    int provider_index() const;
    std::string provider_id() const { return kProviderIds[provider_index()]; }
    std::string text_of(int id) const;
    void set_text(int id, const std::string& s) { SetWindowTextW(GetDlgItem(hwnd_, id), widen(s).c_str()); }
    void refresh_local_models();
    void update_tier_labels();
    void do_test();
    void do_download();
    void do_save();
    bool alive() const { return hwnd_ && IsWindow(hwnd_) && instance == this; }

    HINSTANCE inst_;
    Config cfg_;
    HardwareInfo hw_;
    bool first_;
    std::function<void(const Config&)> on_save_;
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr, bold_ = nullptr;
    UINT dpi_ = 96;
    std::vector<std::string> installed_;
    std::shared_ptr<DlState> dl_;
    std::string key_placeholder_provider_;
};

Window* Window::instance = nullptr;

HWND Window::mk(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font_, TRUE);
    return c;
}
HWND Window::label(const wchar_t* t, int x, int y, int w) { return mk(L"STATIC", t, SS_LEFT, x, y + 4, w, 20, -1); }

bool Window::create() {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst_;
    wc.lpszClassName = L"VoiceControllerSettings";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    dpi_ = GetDpiForSystem();
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi_);
    font_ = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW b = ncm.lfMessageFont;
    b.lfWeight = FW_SEMIBOLD;
    bold_ = CreateFontIndirectW(&b);

    int W = 640, H = first_ ? 640 : 620;
    RECT rc{0, 0, S(W), S(H)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi_);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, first_ ? L"Welcome to VoiceController - Setup" : L"VoiceController Settings", style,
                            (sx - ww) / 2, (sy - wh) / 2, ww, wh, nullptr, nullptr, inst_, this);
    if (!hwnd_) return false;
    build();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    return true;
}

void Window::build() {
    const int L = 16, C = 190, CW = 420;
    int y = 14;
    auto header = [&](const wchar_t* t) {
        HWND h = mk(L"STATIC", t, SS_LEFT, L, y, 600, 20, -1);
        SendMessageW(h, WM_SETFONT, (WPARAM)bold_, TRUE);
        y += 26;
    };
    header(L"AI backend");
    label(L"Provider", L, y, 170);
    HWND cb = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, C, y, CW, 300, ID_PROVIDER);
    for (int i = 0; i < kProviderCount; ++i) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)kProviderLabels[i]);
    for (int i = 0; i < kProviderCount; ++i) if (cfg_.provider == kProviderIds[i]) SendMessageW(cb, CB_SETCURSEL, i, 0);
    if (SendMessageW(cb, CB_GETCURSEL, 0, 0) < 0) SendMessageW(cb, CB_SETCURSEL, 0, 0);
    y += 32;
    label(L"Server URL", L, y, 170);
    mk(L"EDIT", widen(cfg_.base_url).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, C, y, CW, 24, ID_BASEURL, WS_EX_CLIENTEDGE);
    y += 32;
    label(L"API key", L, y, 170);
    HWND key = mk(L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP, C, y, CW, 24, ID_APIKEY, WS_EX_CLIENTEDGE);
    (void)key;
    y += 32;
    label(L"Model", L, y, 170);
    mk(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP, C, y, CW, 300, ID_MODEL);
    set_text(ID_MODEL, cfg_.model);
    y += 32;
    mk(L"BUTTON", L"Test connection", BS_PUSHBUTTON | WS_TABSTOP, C, y, 130, 28, ID_TEST);
    mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, C + 140, y + 5, CW - 140, 20, ID_TESTSTATUS);
    y += 40;

    header(L"Local models (Ollama)");
    label(L"Size", L, y, 170);
    mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, C, y, CW - 110, 300, ID_TIER);
    mk(L"BUTTON", L"Download", BS_PUSHBUTTON | WS_TABSTOP, C + CW - 100, y - 1, 100, 28, ID_DOWNLOAD);
    y += 34;
    HWND pg = mk(PROGRESS_CLASSW, L"", PBS_SMOOTH, C, y, CW - 110, 16, ID_DLPROGRESS);
    SendMessageW(pg, PBM_SETRANGE32, 0, 1000);
    mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, C + CW - 100, y - 6, 100, 26, ID_DLCANCEL);
    ShowWindow(GetDlgItem(hwnd_, ID_DLPROGRESS), SW_HIDE);
    ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_HIDE);
    y += 22;
    mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, C, y, CW, 20, ID_DLSTATUS);
    y += 32;

    header(L"Controls");
    label(L"Push-to-talk button", L, y, 170);
    HWND ptt = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, C, y, CW, 200, ID_PTT);
    SendMessageW(ptt, CB_ADDSTRING, 0, (LPARAM)L"Mouse 4 (XButton1 / Back)");
    SendMessageW(ptt, CB_ADDSTRING, 0, (LPARAM)L"Mouse 5 (XButton2 / Forward)");
    SendMessageW(ptt, CB_ADDSTRING, 0, (LPARAM)L"Either side button");
    SendMessageW(ptt, CB_SETCURSEL, cfg_.ptt_button == "xbutton2" ? 1 : cfg_.ptt_button == "both" ? 2 : 0, 0);
    y += 32;
    label(L"HUD corner", L, y, 170);
    HWND co = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, C, y, CW, 200, ID_CORNER);
    SendMessageW(co, CB_ADDSTRING, 0, (LPARAM)L"Bottom right");
    SendMessageW(co, CB_ADDSTRING, 0, (LPARAM)L"Bottom left");
    SendMessageW(co, CB_SETCURSEL, cfg_.corner == "bottom_left" ? 1 : 0, 0);
    y += 32;
    label(L"Speech engine", L, y, 170);
    HWND be = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, C, y, 200, 200, ID_BACKEND);
    const wchar_t* bl[] = {L"Auto-detect (recommended)", L"NVIDIA GPU (CUDA)", L"AMD/Intel GPU (DirectML)", L"CPU only"};
    for (auto s : bl) SendMessageW(be, CB_ADDSTRING, 0, (LPARAM)s);
    const char* bv[] = {"auto", "cuda", "directml", "cpu"};
    for (int i = 0; i < 4; ++i) if (cfg_.backend_override == bv[i]) SendMessageW(be, CB_SETCURSEL, i, 0);
    if (SendMessageW(be, CB_GETCURSEL, 0, 0) < 0) SendMessageW(be, CB_SETCURSEL, 0, 0);
    std::string gpu = hw_.best() ? hw_.best()->name : "no GPU";
    mk(L"STATIC", widen("Detected: " + gpu).c_str(), SS_LEFT | SS_ENDELLIPSIS, C + 210, y + 4, CW - 210, 20, ID_BACKENDINFO);
    y += 32;
    label(L"Updates", L, y, 170);
    HWND up = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, C, y, CW, 200, ID_UPDATE);
    SendMessageW(up, CB_ADDSTRING, 0, (LPARAM)L"Install updates automatically");
    SendMessageW(up, CB_ADDSTRING, 0, (LPARAM)L"Notify me only");
    SendMessageW(up, CB_ADDSTRING, 0, (LPARAM)L"Never check");
    SendMessageW(up, CB_SETCURSEL, cfg_.update_mode == "notify" ? 1 : cfg_.update_mode == "off" ? 2 : 0, 0);
    y += 34;
    auto check = [&](const wchar_t* t, int id, bool v) {
        HWND c = mk(L"BUTTON", t, BS_AUTOCHECKBOX | WS_TABSTOP, C, y, CW, 22, id);
        SendMessageW(c, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
        y += 26;
    };
    check(L"Speak confirmations aloud", ID_TTS, cfg_.tts_enabled);
    check(L"Block browser Back/Forward while the button is held", ID_SUPPRESS, cfg_.suppress_default_action);
    check(L"Start with Windows", ID_AUTOSTART, cfg_.autostart);
    y += 6;

    mk(L"STATIC", L"Speech recognition and spoken replies always run locally. With a cloud provider, only the transcribed "
                   L"text and tool results are sent to that provider.",
       SS_LEFT, L, y, 600, 36, -1);
    y += 44;
    mk(L"BUTTON", first_ ? L"Finish setup" : L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP, 640 - 16 - 110 - 8 - 110, y, 110, 30, ID_SAVE);
    mk(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 640 - 16 - 110, y, 110, 30, IDCANCEL);

    on_provider_changed(false);
}

int Window::provider_index() const {
    int i = (int)SendMessageW(GetDlgItem(hwnd_, ID_PROVIDER), CB_GETCURSEL, 0, 0);
    return i < 0 ? 0 : i;
}

std::string Window::text_of(int id) const {
    wchar_t buf[2048];
    GetWindowTextW(GetDlgItem(hwnd_, id), buf, ARRAYSIZE(buf));
    return trim(narrow(buf));
}

void Window::on_provider_changed(bool user) {
    std::string p = provider_id();
    if (user) {
        set_text(ID_BASEURL, Config::default_base_url(p));
        set_text(ID_MODEL, Config::default_model(p));
        SendMessageW(GetDlgItem(hwnd_, ID_MODEL), CB_RESETCONTENT, 0, 0);
        set_text(ID_APIKEY, "");
        set_text(ID_TESTSTATUS, "");
    }
    bool local = p == "ollama";
    bool needs_key = !local && p != "custom";
    HWND key = GetDlgItem(hwnd_, ID_APIKEY);
    EnableWindow(key, p != "ollama");
    std::wstring cue = secrets::has_key(p) ? L"(saved in Windows Credential Manager - type to replace)"
                                          : (needs_key ? L"Paste your API key" : L"Optional");
    SendMessageW(key, EM_SETCUEBANNER, FALSE, (LPARAM)cue.c_str());
    EnableWindow(GetDlgItem(hwnd_, ID_BASEURL), p == "ollama" || p == "custom");
    for (int id : {ID_TIER, ID_DOWNLOAD}) EnableWindow(GetDlgItem(hwnd_, id), local);
    if (local) refresh_local_models(); else {
        SendMessageW(GetDlgItem(hwnd_, ID_TIER), CB_RESETCONTENT, 0, 0);
        set_text(ID_DLSTATUS, "Choose Ollama above to download local models.");
    }
}

void Window::update_tier_labels() {
    HWND cb = GetDlgItem(hwnd_, ID_TIER);
    int sel = (int)SendMessageW(cb, CB_GETCURSEL, 0, 0);
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    for (auto& t : ollama_mgr::tiers()) {
        bool inst = std::find(installed_.begin(), installed_.end(), t.tag) != installed_.end() ||
                    std::find(installed_.begin(), installed_.end(), std::string(t.tag) + ":latest") != installed_.end();
        char buf[256];
        snprintf(buf, sizeof(buf), "%s  %s  (%.1f GB)  -  %s%s", t.size, t.tag, t.download_gb,
                 ollama_mgr::fit_badge(t, hw_).c_str(), inst ? "  [installed]" : "");
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)widen(buf).c_str());
    }
    SendMessageW(cb, CB_SETCURSEL, sel < 0 ? 0 : sel, 0);
}

void Window::refresh_local_models() {
    update_tier_labels();
    std::string url = text_of(ID_BASEURL);
    std::thread([this, url] {
        std::vector<ollama_mgr::LocalModel> models;
        bool ok = ollama_mgr::list_installed(url, &models, nullptr);
        ui_post([this, ok, models] {
            if (!alive()) return;
            installed_.clear();
            for (auto& m : models) installed_.push_back(m.name);
            update_tier_labels();
            set_text(ID_DLSTATUS, ok ? std::to_string(models.size()) + " model(s) installed in Ollama."
                                     : "Ollama isn't running yet - Download will install/start it for you.");
        });
    }).detach();
}

void Window::do_test() {
    std::string p = provider_id(), url = text_of(ID_BASEURL), model = text_of(ID_MODEL);
    std::string key = text_of(ID_APIKEY);
    if (key.empty()) key = secrets::get_key(p);
    set_text(ID_TESTSTATUS, "Testing...");
    EnableWindow(GetDlgItem(hwnd_, ID_TEST), FALSE);
    std::thread([this, p, url, model, key] {
        auto prov = agent::make_provider(p, url, model, key);
        auto r = prov->test();
        ui_post([this, r] {
            if (!alive()) return;
            EnableWindow(GetDlgItem(hwnd_, ID_TEST), TRUE);
            set_text(ID_TESTSTATUS, (r.ok ? "OK: " : "Failed: ") + r.message);
            if (r.ok && !r.models.empty()) {
                HWND cb = GetDlgItem(hwnd_, ID_MODEL);
                std::string cur = text_of(ID_MODEL);
                SendMessageW(cb, CB_RESETCONTENT, 0, 0);
                for (auto& m : r.models) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)widen(m).c_str());
                SetWindowTextW(cb, widen(cur).c_str());
            }
        });
    }).detach();
}

void Window::do_download() {
    int idx = (int)SendMessageW(GetDlgItem(hwnd_, ID_TIER), CB_GETCURSEL, 0, 0);
    if (idx < 0) return;
    const auto& tier = ollama_mgr::tiers()[idx];
    std::string tag = tier.tag;
    bool inst = std::find(installed_.begin(), installed_.end(), tag) != installed_.end() ||
                std::find(installed_.begin(), installed_.end(), tag + ":latest") != installed_.end();
    if (inst) {  // already downloaded: just select it
        set_text(ID_MODEL, tag);
        set_text(ID_DLSTATUS, tag + " selected.");
        return;
    }
    if (ollama_mgr::fit_badge(tier, hw_) == "Requires more memory") {
        std::wstring m = L"This model needs about " + std::to_wstring((int)tier.need_gb) +
                         L" GB of memory and your PC has less. It will probably be very slow or fail to load.\n\nDownload anyway?";
        if (MessageBoxW(hwnd_, m.c_str(), L"VoiceController", MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    std::string url = text_of(ID_BASEURL);
    dl_ = std::make_shared<DlState>();
    auto state = dl_;
    EnableWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), FALSE);
    EnableWindow(GetDlgItem(hwnd_, ID_TIER), FALSE);
    ShowWindow(GetDlgItem(hwnd_, ID_DLPROGRESS), SW_SHOW);
    ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_SHOW);
    SendMessageW(GetDlgItem(hwnd_, ID_DLPROGRESS), PBM_SETPOS, 0, 0);
    set_text(ID_DLSTATUS, "Preparing...");

    std::thread([this, url, tag, state] {
        std::string err;
        auto say = [this](const std::string& s) { ui_post([this, s] { if (alive()) set_text(ID_DLSTATUS, s); }); };
        bool ok = ollama_mgr::ensure_ready(url, say, &state->cancel, &err);
        if (ok) {
            auto last = GetTickCount64();
            ok = ollama_mgr::pull(url, tag,
                [&](const std::string& st, unsigned long long done, unsigned long long total) {
                    ULONGLONG now = GetTickCount64();
                    if (now - last < 120 && done != total) return;
                    last = now;
                    char buf[200];
                    int permille = total ? (int)(done * 1000 / total) : 0;
                    if (total) snprintf(buf, sizeof(buf), "%s: %.2f / %.2f GB", st.substr(0, 40).c_str(), done / 1e9, total / 1e9);
                    else snprintf(buf, sizeof(buf), "%s", st.c_str());
                    std::string s = buf;
                    ui_post([this, s, permille] {
                        if (!alive()) return;
                        set_text(ID_DLSTATUS, s);
                        SendMessageW(GetDlgItem(hwnd_, ID_DLPROGRESS), PBM_SETPOS, permille, 0);
                    });
                },
                &state->cancel, &err);
        }
        bool cancelled = state->cancel.load();
        ui_post([this, ok, err, tag, cancelled] {
            if (!alive()) return;
            ShowWindow(GetDlgItem(hwnd_, ID_DLPROGRESS), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_HIDE);
            EnableWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), TRUE);
            EnableWindow(GetDlgItem(hwnd_, ID_TIER), TRUE);
            if (ok) {
                set_text(ID_DLSTATUS, tag + " downloaded and selected.");
                set_text(ID_MODEL, tag);
                refresh_local_models();
            } else {
                set_text(ID_DLSTATUS, cancelled ? "Download cancelled." : "Failed: " + err);
            }
        });
    }).detach();
}

void Window::do_save() {
    Config c = cfg_;
    c.provider = provider_id();
    c.base_url = text_of(ID_BASEURL);
    if (c.base_url.empty()) c.base_url = Config::default_base_url(c.provider);
    c.model = text_of(ID_MODEL);
    if (c.model.empty()) c.model = Config::default_model(c.provider);
    std::string key = text_of(ID_APIKEY);
    if (!key.empty()) secrets::set_key(c.provider, key);
    int ptt = (int)SendMessageW(GetDlgItem(hwnd_, ID_PTT), CB_GETCURSEL, 0, 0);
    c.ptt_button = ptt == 1 ? "xbutton2" : ptt == 2 ? "both" : "xbutton1";
    c.corner = SendMessageW(GetDlgItem(hwnd_, ID_CORNER), CB_GETCURSEL, 0, 0) == 1 ? "bottom_left" : "bottom_right";
    const char* bv[] = {"auto", "cuda", "directml", "cpu"};
    int be = (int)SendMessageW(GetDlgItem(hwnd_, ID_BACKEND), CB_GETCURSEL, 0, 0);
    std::string newbe = bv[be < 0 ? 0 : be];
    if (newbe != c.backend_override) c.failed_backends.clear();  // user changed it: give every backend a fresh chance
    c.backend_override = newbe;
    int up = (int)SendMessageW(GetDlgItem(hwnd_, ID_UPDATE), CB_GETCURSEL, 0, 0);
    c.update_mode = up == 1 ? "notify" : up == 2 ? "off" : "auto";
    c.tts_enabled = IsDlgButtonChecked(hwnd_, ID_TTS) == BST_CHECKED;
    c.suppress_default_action = IsDlgButtonChecked(hwnd_, ID_SUPPRESS) == BST_CHECKED;
    c.autostart = IsDlgButtonChecked(hwnd_, ID_AUTOSTART) == BST_CHECKED;
    c.setup_completed = true;
    c.save();
    auto cb = on_save_;
    DestroyWindow(hwnd_);
    if (cb) cb(c);
}

void Window::on_command(int id, int code) {
    switch (id) {
    case ID_PROVIDER: if (code == CBN_SELCHANGE) on_provider_changed(true); break;
    case ID_TEST: do_test(); break;
    case ID_DOWNLOAD: do_download(); break;
    case ID_DLCANCEL: if (dl_) dl_->cancel = true; break;
    case ID_SAVE: do_save(); break;
    case IDCANCEL: DestroyWindow(hwnd_); break;
    }
}

LRESULT CALLBACK Window::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = reinterpret_cast<Window*>(((CREATESTRUCTW*)l)->lpCreateParams);
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (self) {
        switch (m) {
        case WM_COMMAND: self->on_command(LOWORD(w), HIWORD(w)); return 0;
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            if (self->dl_) self->dl_->cancel = true;
            if (instance == self) instance = nullptr;
            DeleteObject(self->font_);
            DeleteObject(self->bold_);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            delete self;
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

void SettingsWindow::open(HINSTANCE inst, const Config& current, const HardwareInfo& hw, bool first_run,
                          std::function<void(const Config&)> on_save) {
    if (Window::instance) {
        ShowWindow(Window::instance->hwnd(), SW_RESTORE);
        SetForegroundWindow(Window::instance->hwnd());
        return;
    }
    auto* w = new Window(inst, current, hw, first_run, std::move(on_save));
    Window::instance = w;
    if (!w->create()) {
        Window::instance = nullptr;
        delete w;
    }
}

bool SettingsWindow::is_open() { return Window::instance != nullptr; }

}  // namespace vc
