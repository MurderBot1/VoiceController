#include "ui/settings.h"

#include <commctrl.h>

#include <algorithm>
#include <map>
#include <memory>
#include <thread>

#include "agent/providers/model_manager.h"
#include "agent/skills.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "ui/theme.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
using namespace ui;

enum : int {
    ID_TH_SYS = 90, ID_TH_LIGHT, ID_TH_DARK,
    ID_TAB_GENERAL = 96, ID_TAB_SKILLS,
    ID_PROVIDER = 100, ID_BASEURL, ID_APIKEY, ID_MODEL, ID_MODELMENU, ID_TEST,
    ID_TIER = 120, ID_DOWNLOAD, ID_DLCANCEL,
    ID_PTT = 140, ID_CORNER, ID_BACKEND, ID_UPDATE, ID_TTS, ID_SUPPRESS, ID_AUTOSTART, ID_HUDMON,
    ID_SAVE = 160,
    ID_SK_NEW = 200, ID_SK_NAME, ID_SK_DESC, ID_SK_INSTR, ID_SK_SAVE, ID_SK_DELETE,
    ID_ROW0 = 300,  // skill list rows: ID_ROW0 + visible index
};

const char* kProviderIds[] = {"ollama", "openai", "anthropic", "gemini", "groq", "openrouter", "custom"};
const wchar_t* kProviderLabels[] = {L"Ollama  -  local, free, private", L"OpenAI", L"Anthropic (Claude)", L"Google Gemini  -  free tier",
                                    L"Groq  -  free tier, very fast", L"OpenRouter", L"Custom OpenAI-compatible"};
constexpr int kProviderCount = 7;
const char* kBackendValues[] = {"auto", "cuda", "directml", "cpu"};
constexpr int kRowsVisible = 6, kRowH = 58, kRowPitch = 66;

struct DlState { std::atomic<bool> cancel{false}; };
struct Dropdown { std::vector<std::wstring> items; int sel = 0; };
enum class Surface { Bg, Card };
struct Item { BtnInfo info; Surface surface = Surface::Card; };
struct Label { std::wstring text; RECT r; Style st; bool sub; int page; };
struct Card { RECT r; std::wstring title; int page; };
struct Frame { RECT r; int page; };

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
    RECT R(int x, int y, int w, int h) const { return RECT{S(x), S(y), S(x + w), S(y + h)}; }
    static D2D1_RECT_F RF(const RECT& r) { return D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom); }

    HWND add_button(int id, BtnKind kind, const std::wstring& text, int x, int y, int w, int h, Surface surf = Surface::Card);
    HWND add_edit(int id, const std::string& text, int x, int y, int w, int h = 36, bool password = false, bool multiline = false);
    void add_dropdown(int id, const std::wstring& label, std::vector<std::wstring> items, int sel, int x, int y, int w);
    void add_toggle(int id, const std::wstring& label, bool on, int x, int y, int w);
    void add_label(const std::wstring& t, int x, int y, int w, int h, Style st = Style::Label, bool sub = true);
    void build();
    void build_general(int LX, int RX, int CW, int PAD);
    void build_skills(int LX, int RX, int CW, int PAD);
    void show_page(int p);
    void paint();
    void draw_all();
    void draw_item(const DRAWITEMSTRUCT& di);
    void draw_skill_row(const DRAWITEMSTRUCT& di);
    LRESULT on_ctlcolor(HDC dc, HWND ctl);
    void on_command(int id, int code);
    void on_provider_changed(bool user);
    void set_theme(const std::string& m);
    void refresh_theme();
    int dd_sel(int id) const { return dropdowns_.at(id).sel; }
    void pick_dropdown(int id);
    int provider_index() const { return dd_sel(ID_PROVIDER); }
    std::string provider_id() const { return kProviderIds[provider_index()]; }
    std::string text_of(int id) const;
    void set_edit(int id, const std::string& s) { SetWindowTextW(GetDlgItem(hwnd_, id), widen(s).c_str()); }
    void set_caption(int id, const std::wstring& t) { items_[id].info.text = t; InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE); }
    void inval(const RECT& r) { InvalidateRect(hwnd_, &r, FALSE); }
    void refresh_local_models();
    void update_tier_items();
    void do_test();
    void do_download();
    void do_save();
    bool alive() const { return hwnd_ && IsWindow(hwnd_) && instance == this; }
    bool tier_installed(int idx) const;

    // skills page
    void reload_skills(const std::string& select_id = "");
    void rebuild_rows();
    void select_skill(int index);
    void begin_new_skill();
    void save_skill();
    void delete_skill();
    void on_row_click(int id);
    void set_skill_status(const std::wstring& t, bool ok) { sk_status_ = t; sk_status_ok_ = ok; inval(sk_status_rc_); }

    HINSTANCE inst_;
    Config cfg_;
    HardwareInfo hw_;
    bool first_;
    std::function<void(const Config&)> on_save_;
    HWND hwnd_ = nullptr;
    HFONT edit_font_ = nullptr;
    UINT dpi_ = 96;
    Canvas cv_, bcv_;
    std::string orig_mode_, theme_choice_;
    int page_ = 0, build_page_ = -1;

    std::map<int, Item> items_;
    std::map<int, Dropdown> dropdowns_;
    std::map<int, bool> toggles_;
    std::vector<Label> labels_;
    std::vector<Card> cards_;
    std::map<int, Frame> frames_;
    std::vector<int> page_ids_[2];
    RECT hint_rc_{}, detected_rc_{}, test_rc_{}, dl_rc_{}, title_rc_{}, subtitle_rc_{}, sk_status_rc_{}, sk_list_rc_{};
    int W_ = 980, H_ = 760, LX_ = 0, IW_ = 0;

    std::vector<std::string> installed_;
    std::vector<std::string> models_;
    std::shared_ptr<DlState> dl_;
    int test_state_ = 0;  // 0 none, 1 ok, 2 failed
    std::wstring test_text_, dl_text_;
    int dl_permille_ = -1;  // -1 = no bar

    // skills
    std::vector<skills::Skill> skills_;
    std::vector<int> row_ids_;
    int sel_skill_ = -1, scroll_ = 0;
    bool new_mode_ = false;
    std::wstring sk_status_;
    bool sk_status_ok_ = true;
};

Window* Window::instance = nullptr;

// ------------------------------------------------------------------------------------------ building
HWND Window::add_button(int id, BtnKind kind, const std::wstring& text, int x, int y, int w, int h, Surface surf) {
    HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, S(x), S(y), S(w), S(h), hwnd_,
                             (HMENU)(INT_PTR)id, inst_, nullptr);
    enable_hover(b);
    Item it;
    it.info.kind = kind;
    it.info.text = text;
    it.surface = surf;
    items_[id] = it;
    if (build_page_ >= 0) page_ids_[build_page_].push_back(id);
    return b;
}

HWND Window::add_edit(int id, const std::string& text, int x, int y, int w, int h, bool password, bool multiline) {
    // x/y/w/h describe the visible frame; the native edit sits inside it.
    frames_[id] = {R(x, y, w, h), build_page_};
    int eh = multiline ? h - 20 : 20;
    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | (password ? ES_PASSWORD : 0);
    style |= multiline ? (ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL) : ES_AUTOHSCROLL;
    HWND e = CreateWindowExW(0, L"EDIT", widen(text).c_str(), style, S(x + 12), S(y + (h - eh) / 2), S(w - 24), S(eh), hwnd_,
                             (HMENU)(INT_PTR)id, inst_, nullptr);
    SendMessageW(e, WM_SETFONT, (WPARAM)edit_font_, TRUE);
    if (build_page_ >= 0) page_ids_[build_page_].push_back(id);
    return e;
}

void Window::add_label(const std::wstring& t, int x, int y, int w, int h, Style st, bool sub) {
    labels_.push_back({t, R(x, y, w, h), st, sub, build_page_});
}

void Window::add_dropdown(int id, const std::wstring& label, std::vector<std::wstring> items, int sel, int x, int y, int w) {
    add_label(label, x, y, w, 16);
    add_button(id, BtnKind::Dropdown, L"", x, y + 20, w, 36);
    dropdowns_[id] = {std::move(items), sel};
}

void Window::add_toggle(int id, const std::wstring& label, bool on, int x, int y, int w) {
    add_button(id, BtnKind::Toggle, label, x, y, w, 32);
    items_[id].info.selected = on;
    toggles_[id] = on;
}

bool Window::create() {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    orig_mode_ = ui::mode();
    theme_choice_ = cfg_.theme;
    ui::set_mode(cfg_.theme);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst_;
    wc.lpszClassName = L"VoiceControllerSettings";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst_, MAKEINTRESOURCEW(100));
    RegisterClassExW(&wc);
    dpi_ = GetDpiForSystem();
    if (!cv_.init(dpi_ / 96.f) || !bcv_.init(dpi_ / 96.f)) return false;
    edit_font_ = bcv_.gdi_font(Style::Body);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT rc{0, 0, S(W_), S(H_)};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi_);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = wa.left + std::max(0, (int)((wa.right - wa.left) - ww) / 2), y = wa.top + std::max(0, (int)((wa.bottom - wa.top) - wh) / 2);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, first_ ? L"Welcome to VoiceController" : L"VoiceController Settings", style, x, y, ww, wh,
                            nullptr, nullptr, inst_, this);
    if (!hwnd_) return false;
    apply_window_theme(hwnd_);
    build();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    return true;
}

void Window::build() {
    const int M = 28, GAP = 24, CW = (W_ - 2 * M - GAP) / 2, PAD = 20;
    const int LX = M, RX = M + CW + GAP;
    LX_ = LX;
    IW_ = CW - 2 * PAD;

    // ---- header (global)
    build_page_ = -1;
    title_rc_ = R(M, 20, 340, 34);
    subtitle_rc_ = R(M, 56, 640, 20);
    add_button(ID_TAB_GENERAL, BtnKind::Segment, L"General", 392, 24, 96, 32, Surface::Bg);
    add_button(ID_TAB_SKILLS, BtnKind::Segment, L"Skills", 494, 24, 96, 32, Surface::Bg);
    add_button(ID_TH_SYS, BtnKind::Segment, L"System", W_ - M - 3 * 74 - 12, 24, 74, 32, Surface::Bg);
    add_button(ID_TH_LIGHT, BtnKind::Segment, L"Light", W_ - M - 2 * 74 - 6, 24, 74, 32, Surface::Bg);
    add_button(ID_TH_DARK, BtnKind::Segment, L"Dark", W_ - M - 74, 24, 74, 32, Surface::Bg);
    add_label(L"Theme", W_ - M - 3 * 74 - 12 - 66, 32, 56, 18);
    items_[ID_TAB_GENERAL].info.selected = true;
    items_[ID_TH_SYS].info.selected = theme_choice_ == "system";
    items_[ID_TH_LIGHT].info.selected = theme_choice_ == "light";
    items_[ID_TH_DARK].info.selected = theme_choice_ == "dark";

    build_page_ = 0;
    build_general(LX, RX, CW, PAD);
    build_page_ = 1;
    build_skills(LX, RX, CW, PAD);

    // ---- footer (global)
    build_page_ = -1;
    hint_rc_ = R(M, H_ - 58, 560, 36);
    add_button(ID_SAVE, BtnKind::Primary, first_ ? L"Finish setup" : L"Save", W_ - M - 140, H_ - 62, 140, 40, Surface::Bg);
    add_button(IDCANCEL, BtnKind::Secondary, L"Cancel", W_ - M - 140 - 12 - 110, H_ - 62, 110, 40, Surface::Bg);

    show_page(0);
    on_provider_changed(false);
}

void Window::build_general(int LX, int RX, int CW, int PAD) {
    const int IW = CW - 2 * PAD;

    // ---- left: AI backend card
    int y = 96;
    cards_.push_back({R(LX, y, CW, 380), L"AI backend", 0});
    int ry = y + 54;
    std::vector<std::wstring> prov(kProviderLabels, kProviderLabels + kProviderCount);
    int psel = 0;
    for (int i = 0; i < kProviderCount; ++i) if (cfg_.provider == kProviderIds[i]) psel = i;
    add_dropdown(ID_PROVIDER, L"Provider", prov, psel, LX + PAD, ry, IW);
    ry += 66;
    add_label(L"Server URL", LX + PAD, ry, IW, 16);
    add_edit(ID_BASEURL, cfg_.base_url, LX + PAD, ry + 20, IW);
    ry += 66;
    add_label(L"API key", LX + PAD, ry, IW, 16);
    add_edit(ID_APIKEY, "", LX + PAD, ry + 20, IW, 36, true);
    ry += 66;
    add_label(L"Model", LX + PAD, ry, IW, 16);
    add_edit(ID_MODEL, cfg_.model, LX + PAD, ry + 20, IW - 44);
    add_button(ID_MODELMENU, BtnKind::Chevron, L"", LX + PAD + IW - 36, ry + 20, 36, 36);
    ry += 70;
    add_button(ID_TEST, BtnKind::Secondary, L"Test connection", LX + PAD, ry, 150, 36);
    test_rc_ = R(LX + PAD + 162, ry, IW - 162, 36);

    // ---- left: local models card
    y = 96 + 380 + 16;
    cards_.push_back({R(LX, y, CW, 178), L"Local models (Ollama)", 0});
    ry = y + 54;
    add_dropdown(ID_TIER, L"Model size", {L""}, 0, LX + PAD, ry, IW - 122);
    add_button(ID_DOWNLOAD, BtnKind::Primary, L"Download", LX + PAD + IW - 110, ry + 20, 110, 36);
    add_button(ID_DLCANCEL, BtnKind::Secondary, L"Cancel", LX + PAD + IW - 110, ry + 20, 110, 36);
    ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_HIDE);
    dl_rc_ = R(LX + PAD, ry + 66, IW, 34);

    // ---- right: controls card
    cards_.push_back({R(RX, 96, CW, 452), L"Controls", 0});
    ry = 96 + 54;
    add_dropdown(ID_PTT, L"Push-to-talk button", {L"Mouse 4  (Back side button)", L"Mouse 5  (Forward side button)", L"Either side button"},
                 cfg_.ptt_button == "xbutton2" ? 1 : cfg_.ptt_button == "both" ? 2 : 0, RX + PAD, ry, IW);
    ry += 66;
    {   // HUD position and monitor share one row
        int half = (IW - 12) / 2;
        add_dropdown(ID_CORNER, L"HUD position", {L"Bottom right", L"Bottom left"}, cfg_.corner == "bottom_left" ? 1 : 0, RX + PAD, ry, half);
        add_dropdown(ID_HUDMON, L"HUD monitor", {L"Main monitor", L"Monitor of the active window"}, cfg_.hud_monitor == "active" ? 1 : 0,
                     RX + PAD + half + 12, ry, half);
    }
    ry += 66;
    int bsel = 0;
    for (int i = 0; i < 4; ++i) if (cfg_.backend_override == kBackendValues[i]) bsel = i;
    add_dropdown(ID_BACKEND, L"Speech engine", {L"Auto-detect  (recommended)", L"NVIDIA GPU  (CUDA)", L"AMD / Intel GPU  (DirectML)", L"CPU only"}, bsel,
                 RX + PAD, ry, IW);
    detected_rc_ = R(RX + PAD + 110, ry, IW - 110, 16);
    {
        std::string gpu = hw_.best() ? hw_.best()->name : "no GPU detected";
        labels_.push_back({widen("Detected: " + gpu), detected_rc_, Style::Small, true, 0});
    }
    ry += 66;
    add_dropdown(ID_UPDATE, L"Updates", {L"Install updates automatically", L"Notify me only", L"Never check"},
                 cfg_.update_mode == "notify" ? 1 : cfg_.update_mode == "off" ? 2 : 0, RX + PAD, ry, IW);
    ry += 70;
    add_toggle(ID_TTS, L"Speak answers aloud", cfg_.tts_enabled, RX + PAD, ry, IW);
    ry += 40;
    add_toggle(ID_SUPPRESS, L"Block browser Back/Forward while held", cfg_.suppress_default_action, RX + PAD, ry, IW);
    ry += 40;
    add_toggle(ID_AUTOSTART, L"Start with Windows", cfg_.autostart, RX + PAD, ry, IW);

    // ---- right: privacy card
    int py = 96 + 452 + 16;
    cards_.push_back({R(RX, py, CW, 106), L"Privacy", 0});
    add_label(L"Speech recognition and spoken replies always run on your PC. With a cloud AI provider, only the transcribed text and the "
              L"results of tool calls are sent to that provider.",
              RX + PAD, py + 46, IW, 52, Style::Small, true);
}

void Window::build_skills(int LX, int RX, int CW, int PAD) {
    const int IW = CW - 2 * PAD;
    // ---- left: skill list
    cards_.push_back({R(LX, 96, CW, 570), L"Your skills", 1});
    sk_list_rc_ = R(LX + PAD, 96 + 54, IW, kRowsVisible * kRowPitch);
    add_button(ID_SK_NEW, BtnKind::Primary, L"+  New skill", LX + PAD, 96 + 570 - PAD - 38, IW, 38);

    // ---- right: details
    cards_.push_back({R(RX, 96, CW, 570), L"Skill details", 1});
    int ry = 96 + 54;
    add_label(L"Name", RX + PAD, ry, IW, 16);
    add_edit(ID_SK_NAME, "", RX + PAD, ry + 20, IW);
    ry += 66;
    add_label(L"When it applies (one sentence)", RX + PAD, ry, IW, 16);
    add_edit(ID_SK_DESC, "", RX + PAD, ry + 20, IW);
    ry += 66;
    add_label(L"Instructions for the assistant", RX + PAD, ry, IW, 16);
    add_edit(ID_SK_INSTR, "", RX + PAD, ry + 20, IW, 196, false, true);
    ry += 20 + 196 + 10;
    sk_status_rc_ = R(RX + PAD, ry, IW, 34);
    add_button(ID_SK_DELETE, BtnKind::Secondary, L"Delete", RX + PAD + IW - 130 - 10 - 100, 96 + 570 - PAD - 38, 100, 38);
    add_button(ID_SK_SAVE, BtnKind::Primary, L"Save skill", RX + PAD + IW - 130, 96 + 570 - PAD - 38, 130, 38);
    add_label(L"Tip: say \"create a skill that...\" and the assistant writes one for you (while Create skill is switched on).", RX + PAD,
              96 + 570 - PAD - 38 - 50, IW, 36, Style::Small, true);
}

void Window::show_page(int p) {
    page_ = p;
    for (int pg = 0; pg < 2; ++pg)
        for (int id : page_ids_[pg]) ShowWindow(GetDlgItem(hwnd_, id), pg == p ? SW_SHOW : SW_HIDE);
    for (int id : row_ids_) ShowWindow(GetDlgItem(hwnd_, id), p == 1 ? SW_SHOW : SW_HIDE);
    if (p == 0) {
        // keep the download/cancel pair consistent
        bool busy = dl_ && !dl_->cancel.load() && dl_permille_ >= 0;
        ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), busy ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), busy ? SW_HIDE : SW_SHOW);
    } else {
        reload_skills();
    }
    items_[ID_TAB_GENERAL].info.selected = p == 0;
    items_[ID_TAB_SKILLS].info.selected = p == 1;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// ------------------------------------------------------------------------------------------ painting
void Window::draw_all() {
    const Palette& p = palette();
    cv_.clear(col(p.bg));
    float s = cv_.s();

    cv_.text(first_ ? L"Welcome to VoiceController" : L"VoiceController", RF(title_rc_), Style::Title, col(p.text), Align::Left, true);
    std::wstring sub = first_ ? L"Let's get you set up. You can change all of this later from the tray icon."
                              : L"Voice control for your PC   -   v" + widen(VC_VERSION_STRING);
    cv_.text(sub, RF(subtitle_rc_), Style::Subtitle, col(p.sub), Align::Left, true);

    for (auto& c : cards_) {
        if (c.page != page_) continue;
        cv_.fill_round(RF(c.r), 14, col(p.card));
        cv_.stroke_round(RF(c.r), 14, col(p.border));
        cv_.text(c.title, D2D1::RectF((float)c.r.left + 20 * s, (float)c.r.top + 16 * s, (float)c.r.right - 20 * s, (float)c.r.top + 42 * s),
                 Style::H2, col(p.text), Align::Left, true);
    }
    for (auto& l : labels_) {
        if (l.page >= 0 && l.page != page_) continue;
        bool wrap = l.st == Style::Small && (l.r.bottom - l.r.top) > S(20);
        Align al = (l.text == L"Theme" || l.text.rfind(L"Detected:", 0) == 0) ? Align::Right : Align::Left;
        cv_.text(l.text, RF(l.r), l.st, col(l.sub ? p.sub : p.text), al, !wrap, wrap);
    }
    HWND focus = GetFocus();
    for (auto& [id, f] : frames_) {
        if (f.page != page_) continue;
        HWND e = GetDlgItem(hwnd_, id);
        bool en = IsWindowEnabled(e) != FALSE, fo = focus == e;
        cv_.fill_round(RF(f.r), 9, col(en ? p.input_bg : p.card));
        cv_.stroke_round(RF(f.r), 9, col(fo ? p.accent : p.input_border), fo ? 1.6f : 1.f);
    }

    if (page_ == 0) {
        if (!test_text_.empty())
            cv_.text(test_text_, RF(test_rc_), Style::Small, col(test_state_ == 1 ? p.ok : test_state_ == 2 ? p.danger : p.sub), Align::Left, true, false);
        if (dl_permille_ >= 0) {
            float bh = 6 * s;
            D2D1_RECT_F track = D2D1::RectF((float)dl_rc_.left, (float)dl_rc_.top + 2 * s, (float)dl_rc_.right, (float)dl_rc_.top + 2 * s + bh);
            cv_.fill_round(track, 3, col(p.track));
            D2D1_RECT_F fill = track;
            fill.right = track.left + (track.right - track.left) * std::clamp(dl_permille_, 0, 1000) / 1000.f;
            if (fill.right - fill.left > 1) cv_.fill_round(fill, 3, col(p.accent));
            cv_.text(dl_text_, D2D1::RectF((float)dl_rc_.left, (float)dl_rc_.top + 14 * s, (float)dl_rc_.right, (float)dl_rc_.bottom), Style::Small,
                     col(p.sub), Align::Left, false, false);
        } else {
            cv_.text(dl_text_, RF(dl_rc_), Style::Small, col(p.sub), Align::Left, false, true);
        }
    } else {
        if (skills_.empty())
            cv_.text(L"No skills yet.", RF(sk_list_rc_), Style::Body, col(p.sub), Align::Left, false, false);
        if (!sk_status_.empty())
            cv_.text(sk_status_, RF(sk_status_rc_), Style::Small, col(sk_status_ok_ ? p.ok : p.danger), Align::Left, false, true);
        if ((int)skills_.size() > kRowsVisible) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%d-%d of %d  (scroll for more)", scroll_ + 1, std::min((int)skills_.size(), scroll_ + kRowsVisible), (int)skills_.size());
            RECT r = sk_list_rc_;
            r.top = r.bottom - S(0);
            cv_.text(widen(buf), D2D1::RectF((float)sk_list_rc_.left, (float)sk_list_rc_.bottom - 2 * s, (float)sk_list_rc_.right, (float)sk_list_rc_.bottom + 18 * s),
                     Style::Small, col(p.sub), Align::Left, false, false);
        }
    }
    cv_.text(first_ ? L"Your choices are saved when you finish setup."
                    : (page_ == 1 ? L"Skills are saved with the Save skill button; other settings when you click Save."
                                  : L"Changes are applied when you click Save."),
             RF(hint_rc_), Style::Small, col(p.sub), Align::Left, true);
}

void Window::paint() {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd_, &ps);
    RECT rc;
    GetClientRect(hwnd_, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (cv_.begin(mem, rc)) {
        draw_all();
        cv_.end();
    }
    BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left,
           ps.rcPaint.top, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd_, &ps);
}

void Window::draw_skill_row(const DRAWITEMSTRUCT& di) {
    const Palette& p = palette();
    int idx = scroll_ + ((int)di.CtlID - ID_ROW0);
    if (idx < 0 || idx >= (int)skills_.size()) return;
    const auto& sk = skills_[idx];
    bool sel = idx == sel_skill_ && !new_mode_;
    bool hover = is_hovered(di.hwndItem);
    RECT rc = di.rcItem;
    float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top), s = bcv_.s();
    if (!bcv_.begin(di.hDC, rc)) return;
    bcv_.clear(col(p.card));
    D2D1_RECT_F r = D2D1::RectF(0, 0, w, h);
    bcv_.fill_round(r, 10, col(sel ? p.hover_fill : (hover ? p.hover_fill : p.input_bg)));
    bcv_.stroke_round(r, 10, col(sel ? p.accent : p.input_border), sel ? 1.6f : 1.f);
    float tx = 14 * s, sw = 40 * s, sh = 22 * s, sx = w - 14 * s - sw;
    bcv_.text(widen(sk.name), D2D1::RectF(tx, 8 * s, sx - 12 * s, 28 * s), Style::Bold, col(sk.enabled ? p.text : p.sub), Align::Left, true);
    bcv_.text(widen(sk.description), D2D1::RectF(tx, 29 * s, sx - 12 * s, h - 6 * s), Style::Small, col(p.sub), Align::Left, true);
    D2D1_RECT_F track = D2D1::RectF(sx, (h - sh) / 2, sx + sw, (h - sh) / 2 + sh);
    bcv_.fill_round(track, 11, col(sk.enabled ? p.accent : p.track));
    bcv_.fill_ellipse(sk.enabled ? sx + sw - sh / 2 : sx + sh / 2, h / 2, sh / 2 - 3 * s, sh / 2 - 3 * s, col(sk.enabled ? p.accent_text : (is_dark() ? 0xC9CFDB : 0xFFFFFF)));
    if (sk.builtin) bcv_.text(L"Built-in", D2D1::RectF(sx - 80 * s, 6 * s, sx - 8 * s, 26 * s), Style::Small, col(p.accent), Align::Right, true);
    bcv_.end();
}

void Window::draw_item(const DRAWITEMSTRUCT& di) {
    int id = (int)di.CtlID;
    if (id >= ID_ROW0) { draw_skill_row(di); return; }
    auto it = items_.find(id);
    if (it == items_.end()) return;
    const Palette& p = palette();
    BtnInfo info = it->second.info;
    info.surface = it->second.surface == Surface::Card ? p.card : p.bg;
    auto dd = dropdowns_.find(id);
    if (dd != dropdowns_.end() && !dd->second.items.empty()) info.text = dd->second.items[std::clamp(dd->second.sel, 0, (int)dd->second.items.size() - 1)];
    draw_button(bcv_, di, info);
}

LRESULT Window::on_ctlcolor(HDC dc, HWND ctl) {
    const Palette& p = palette();
    bool en = IsWindowEnabled(ctl) != FALSE;
    LONG st = GetWindowLongW(ctl, GWL_STYLE);
    bool ro = (st & ES_READONLY) != 0;
    SetTextColor(dc, colorref(en && !ro ? p.text : (ro ? p.sub : p.disabled)));
    SetBkColor(dc, colorref(en ? p.input_bg : p.card));
    return (LRESULT)(en ? brush_input() : brush_card());
}

// ------------------------------------------------------------------------------------------ general behaviour
std::string Window::text_of(int id) const {
    wchar_t buf[8192];
    GetWindowTextW(GetDlgItem(hwnd_, id), buf, ARRAYSIZE(buf));
    return trim(narrow(buf));
}

void Window::refresh_theme() {
    apply_window_theme(hwnd_);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void Window::set_theme(const std::string& m) {
    theme_choice_ = m;
    ui::set_mode(m);
    items_[ID_TH_SYS].info.selected = m == "system";
    items_[ID_TH_LIGHT].info.selected = m == "light";
    items_[ID_TH_DARK].info.selected = m == "dark";
    refresh_theme();
}

void Window::pick_dropdown(int id) {
    auto& d = dropdowns_[id];
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < d.items.size(); ++i)
        AppendMenuW(menu, MF_STRING | ((int)i == d.sel ? MF_CHECKED : 0), (UINT_PTR)(i + 1), d.items[i].c_str());
    HWND btn = GetDlgItem(hwnd_, id);
    RECT r;
    GetWindowRect(btn, &r);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.left, r.bottom + S(4), 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (cmd > 0 && cmd - 1 != d.sel) {
        d.sel = cmd - 1;
        InvalidateRect(btn, nullptr, FALSE);
        if (id == ID_PROVIDER) on_provider_changed(true);
        if (id == ID_TIER) update_tier_items();
    }
}

bool Window::tier_installed(int idx) const {
    if (idx < 0 || idx >= (int)ollama_mgr::tiers().size()) return false;
    std::string tag = ollama_mgr::tiers()[idx].tag;
    return std::find(installed_.begin(), installed_.end(), tag) != installed_.end() ||
           std::find(installed_.begin(), installed_.end(), tag + ":latest") != installed_.end();
}

void Window::on_provider_changed(bool user) {
    std::string p = provider_id();
    if (user) {
        set_edit(ID_BASEURL, Config::default_base_url(p));
        set_edit(ID_MODEL, Config::default_model(p));
        set_edit(ID_APIKEY, "");
        models_.clear();
        test_text_.clear();
        test_state_ = 0;
        inval(test_rc_);
    }
    bool local = p == "ollama";
    bool needs_key = !local && p != "custom";
    HWND key = GetDlgItem(hwnd_, ID_APIKEY);
    EnableWindow(key, !local);
    std::wstring cue = secrets::has_key(p) ? L"Saved in Windows Credential Manager - type to replace" : (needs_key ? L"Paste your API key" : L"Optional");
    SendMessageW(key, EM_SETCUEBANNER, FALSE, (LPARAM)cue.c_str());
    EnableWindow(GetDlgItem(hwnd_, ID_BASEURL), local || p == "custom");
    for (int id : {ID_TIER, ID_DOWNLOAD}) EnableWindow(GetDlgItem(hwnd_, id), local);
    for (auto& [id, f] : frames_) inval(f.r);
    if (local) {
        refresh_local_models();
    } else {
        dropdowns_[ID_TIER].items = {L"Select Ollama as the provider to manage local models"};
        dropdowns_[ID_TIER].sel = 0;
        dl_text_ = L"";
        dl_permille_ = -1;
        InvalidateRect(GetDlgItem(hwnd_, ID_TIER), nullptr, FALSE);
        inval(dl_rc_);
    }
}

void Window::update_tier_items() {
    auto& d = dropdowns_[ID_TIER];
    int sel = std::max(0, d.sel);
    d.items.clear();
    int i = 0;
    for (auto& t : ollama_mgr::tiers()) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%s   %s   %.1f GB   -   %s%s", t.size, t.tag, t.download_gb, ollama_mgr::fit_badge(t, hw_).c_str(),
                 tier_installed(i) ? "   (installed)" : "");
        d.items.push_back(widen(buf));
        ++i;
    }
    d.sel = std::min(sel, (int)d.items.size() - 1);
    set_caption(ID_DOWNLOAD, tier_installed(d.sel) ? L"Use model" : L"Download");
    InvalidateRect(GetDlgItem(hwnd_, ID_TIER), nullptr, FALSE);
}

void Window::refresh_local_models() {
    update_tier_items();
    std::string url = text_of(ID_BASEURL);
    std::thread([this, url] {
        std::vector<ollama_mgr::LocalModel> models;
        bool ok = ollama_mgr::list_installed(url, &models, nullptr);
        ui_post([this, ok, models] {
            if (!alive()) return;
            installed_.clear();
            for (auto& m : models) installed_.push_back(m.name);
            update_tier_items();
            dl_text_ = ok ? widen(std::to_string(models.size()) + " model(s) installed in Ollama.")
                          : L"Ollama isn't running yet - Download will install and start it for you.";
            dl_permille_ = -1;
            inval(dl_rc_);
        });
    }).detach();
}

void Window::do_test() {
    std::string p = provider_id(), url = text_of(ID_BASEURL), model = text_of(ID_MODEL);
    std::string key = text_of(ID_APIKEY);
    if (key.empty()) key = secrets::get_key(p);
    test_text_ = L"Testing...";
    test_state_ = 0;
    inval(test_rc_);
    EnableWindow(GetDlgItem(hwnd_, ID_TEST), FALSE);
    std::thread([this, p, url, model, key] {
        auto prov = agent::make_provider(p, url, model, key);
        auto r = prov->test();
        ui_post([this, r] {
            if (!alive()) return;
            EnableWindow(GetDlgItem(hwnd_, ID_TEST), TRUE);
            test_text_ = widen(r.message);
            test_state_ = r.ok ? 1 : 2;
            inval(test_rc_);
            if (r.ok) models_ = r.models;
        });
    }).detach();
}

void Window::do_download() {
    int idx = dd_sel(ID_TIER);
    if (idx < 0 || idx >= (int)ollama_mgr::tiers().size()) return;
    const auto& tier = ollama_mgr::tiers()[idx];
    std::string tag = tier.tag;
    if (tier_installed(idx)) {  // already downloaded: just select it
        set_edit(ID_MODEL, tag);
        dl_text_ = widen(tag + " selected.");
        inval(dl_rc_);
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
    ShowWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), SW_HIDE);
    ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_SHOW);
    EnableWindow(GetDlgItem(hwnd_, ID_TIER), FALSE);
    dl_permille_ = 0;
    dl_text_ = L"Preparing...";
    inval(dl_rc_);

    std::thread([this, url, tag, state] {
        std::string err;
        auto say = [this](const std::string& s) { ui_post([this, s] { if (alive()) { dl_text_ = widen(s); inval(dl_rc_); } }); };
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
                    if (total) snprintf(buf, sizeof(buf), "%s:  %.2f / %.2f GB", st.substr(0, 40).c_str(), done / 1e9, total / 1e9);
                    else snprintf(buf, sizeof(buf), "%s", st.c_str());
                    std::string s = buf;
                    ui_post([this, s, permille] {
                        if (!alive()) return;
                        dl_text_ = widen(s);
                        dl_permille_ = permille;
                        inval(dl_rc_);
                    });
                },
                &state->cancel, &err);
        }
        bool cancelled = state->cancel.load();
        ui_post([this, ok, err, tag, cancelled] {
            if (!alive()) return;
            ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), SW_SHOW);
            EnableWindow(GetDlgItem(hwnd_, ID_TIER), TRUE);
            dl_permille_ = -1;
            if (ok) {
                dl_text_ = widen(tag + " downloaded and selected.");
                set_edit(ID_MODEL, tag);
                refresh_local_models();
            } else {
                dl_text_ = cancelled ? L"Download cancelled." : widen("Failed: " + err);
            }
            inval(dl_rc_);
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
    int ptt = dd_sel(ID_PTT);
    c.ptt_button = ptt == 1 ? "xbutton2" : ptt == 2 ? "both" : "xbutton1";
    c.corner = dd_sel(ID_CORNER) == 1 ? "bottom_left" : "bottom_right";
    c.hud_monitor = dd_sel(ID_HUDMON) == 1 ? "active" : "primary";
    std::string newbe = kBackendValues[std::clamp(dd_sel(ID_BACKEND), 0, 3)];
    if (newbe != c.backend_override) c.failed_backends.clear();  // user changed it: give every backend a fresh chance
    c.backend_override = newbe;
    int up = dd_sel(ID_UPDATE);
    c.update_mode = up == 1 ? "notify" : up == 2 ? "off" : "auto";
    c.tts_enabled = toggles_[ID_TTS];
    c.suppress_default_action = toggles_[ID_SUPPRESS];
    c.autostart = toggles_[ID_AUTOSTART];
    c.theme = theme_choice_;
    c.setup_completed = true;
    c.save();
    auto cb = on_save_;
    orig_mode_ = theme_choice_;  // keep the chosen theme
    DestroyWindow(hwnd_);
    if (cb) cb(c);
}

// ------------------------------------------------------------------------------------------ skills page
void Window::reload_skills(const std::string& select_id) {
    skills_ = skills::load();
    scroll_ = std::clamp(scroll_, 0, std::max(0, (int)skills_.size() - kRowsVisible));
    int sel = -1;
    if (!select_id.empty()) {
        for (size_t i = 0; i < skills_.size(); ++i) if (skills_[i].id == select_id) sel = (int)i;
    } else if (!new_mode_ && sel_skill_ >= 0 && sel_skill_ < (int)skills_.size()) {
        sel = sel_skill_;
    }
    if (sel < 0 && !new_mode_ && !skills_.empty()) sel = 0;
    rebuild_rows();
    if (new_mode_ && select_id.empty()) {
        // keep the empty editor
    } else {
        select_skill(sel);
    }
}

void Window::rebuild_rows() {
    for (int id : row_ids_) {
        DestroyWindow(GetDlgItem(hwnd_, id));
        items_.erase(id);
    }
    row_ids_.clear();
    int n = std::min(kRowsVisible, (int)skills_.size() - scroll_);
    for (int i = 0; i < n; ++i) {
        int id = ID_ROW0 + i;
        HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | (page_ == 1 ? WS_VISIBLE : 0) | WS_TABSTOP | BS_OWNERDRAW, S(LX_ + 20),
                                 S(96 + 54 + i * kRowPitch), S(IW_), S(kRowH), hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
        enable_hover(b);
        row_ids_.push_back(id);
    }
    inval(R(0, 96, W_, 600));
}

void Window::select_skill(int index) {
    sel_skill_ = index;
    new_mode_ = false;
    bool valid = index >= 0 && index < (int)skills_.size();
    const skills::Skill* s = valid ? &skills_[index] : nullptr;
    set_edit(ID_SK_NAME, s ? s->name : "");
    set_edit(ID_SK_DESC, s ? s->description : "");
    set_edit(ID_SK_INSTR, s ? s->instructions : "");
    bool ro = !s || s->builtin;
    for (int id : {ID_SK_NAME, ID_SK_DESC, ID_SK_INSTR}) {
        SendMessageW(GetDlgItem(hwnd_, id), EM_SETREADONLY, ro, 0);
        EnableWindow(GetDlgItem(hwnd_, id), s != nullptr);
    }
    EnableWindow(GetDlgItem(hwnd_, ID_SK_SAVE), s && !s->builtin);
    EnableWindow(GetDlgItem(hwnd_, ID_SK_DELETE), s && !s->builtin);
    set_skill_status(s && s->builtin ? L"Built-in skill: you can switch it on or off, but not edit or delete it." : L"", true);
    for (auto& [id, f] : frames_) if (f.page == 1) inval(f.r);
    for (int id : row_ids_) InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
}

void Window::begin_new_skill() {
    new_mode_ = true;
    sel_skill_ = -1;
    for (int id : {ID_SK_NAME, ID_SK_DESC, ID_SK_INSTR}) {
        set_edit(id, "");
        SendMessageW(GetDlgItem(hwnd_, id), EM_SETREADONLY, FALSE, 0);
        EnableWindow(GetDlgItem(hwnd_, id), TRUE);
    }
    EnableWindow(GetDlgItem(hwnd_, ID_SK_SAVE), TRUE);
    EnableWindow(GetDlgItem(hwnd_, ID_SK_DELETE), FALSE);
    set_skill_status(L"New skill: fill in the three fields, then click Save skill.", true);
    for (auto& [id, f] : frames_) if (f.page == 1) inval(f.r);
    for (int id : row_ids_) InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
    SetFocus(GetDlgItem(hwnd_, ID_SK_NAME));
}

void Window::save_skill() {
    skills::Skill s;
    if (!new_mode_ && sel_skill_ >= 0 && sel_skill_ < (int)skills_.size()) {
        s = skills_[sel_skill_];  // keeps id and enabled flag
        if (s.builtin) return;
    }
    s.name = text_of(ID_SK_NAME);
    s.description = text_of(ID_SK_DESC);
    s.instructions = text_of(ID_SK_INSTR);
    std::string err;
    if (!skills::upsert(s, &err)) {
        set_skill_status(widen(err), false);
        return;
    }
    std::string id = s.id.empty() ? skills::slugify(s.name) : s.id;
    new_mode_ = false;
    reload_skills(id);
    set_skill_status(L"Skill saved.", true);
}

void Window::delete_skill() {
    if (sel_skill_ < 0 || sel_skill_ >= (int)skills_.size() || skills_[sel_skill_].builtin) return;
    std::wstring msg = L"Delete the skill \"" + widen(skills_[sel_skill_].name) + L"\"?";
    if (MessageBoxW(hwnd_, msg.c_str(), L"VoiceController", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::string err;
    if (!skills::remove(skills_[sel_skill_].id, &err)) { set_skill_status(widen(err), false); return; }
    sel_skill_ = -1;
    new_mode_ = false;
    reload_skills();
    set_skill_status(L"Skill deleted.", true);
}

void Window::on_row_click(int id) {
    int idx = scroll_ + (id - ID_ROW0);
    if (idx < 0 || idx >= (int)skills_.size()) return;
    // A click on the switch (right edge of the row) toggles the skill; anywhere else selects it.
    POINT pt;
    GetCursorPos(&pt);
    RECT r;
    GetWindowRect(GetDlgItem(hwnd_, id), &r);
    if (pt.x > r.right - S(70)) {
        bool now = !skills_[idx].enabled;
        skills::set_enabled(skills_[idx].id, now);
        skills_[idx].enabled = now;
        InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
        return;
    }
    select_skill(idx);
}

void Window::on_command(int id, int code) {
    if (id == ID_BASEURL || id == ID_APIKEY || id == ID_MODEL || id == ID_SK_NAME || id == ID_SK_DESC || id == ID_SK_INSTR) {
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) inval(frames_[id].r);
        return;
    }
    if (code != BN_CLICKED) return;
    if (id >= ID_ROW0) { on_row_click(id); return; }
    switch (id) {
    case ID_TAB_GENERAL: show_page(0); break;
    case ID_TAB_SKILLS: show_page(1); break;
    case ID_TH_SYS: set_theme("system"); break;
    case ID_TH_LIGHT: set_theme("light"); break;
    case ID_TH_DARK: set_theme("dark"); break;
    case ID_PROVIDER: case ID_TIER: case ID_PTT: case ID_CORNER: case ID_HUDMON: case ID_BACKEND: case ID_UPDATE: pick_dropdown(id); break;
    case ID_TTS: case ID_SUPPRESS: case ID_AUTOSTART:
        toggles_[id] = !toggles_[id];
        items_[id].info.selected = toggles_[id];
        InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
        break;
    case ID_MODELMENU: {
        HMENU menu = CreatePopupMenu();
        if (models_.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Click \"Test connection\" to list available models");
        for (size_t i = 0; i < models_.size() && i < 200; ++i) AppendMenuW(menu, MF_STRING, (UINT_PTR)(i + 1), widen(models_[i]).c_str());
        RECT r;
        GetWindowRect(GetDlgItem(hwnd_, ID_MODELMENU), &r);
        int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.right, r.bottom + S(4), 0, hwnd_, nullptr);
        DestroyMenu(menu);
        if (cmd > 0) set_edit(ID_MODEL, models_[cmd - 1]);
        break;
    }
    case ID_TEST: do_test(); break;
    case ID_DOWNLOAD: do_download(); break;
    case ID_DLCANCEL: if (dl_) dl_->cancel = true; break;
    case ID_SK_NEW: begin_new_skill(); break;
    case ID_SK_SAVE: save_skill(); break;
    case ID_SK_DELETE: delete_skill(); break;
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
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: self->paint(); return 0;
        case WM_DRAWITEM: self->draw_item(*reinterpret_cast<DRAWITEMSTRUCT*>(l)); return TRUE;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC: return self->on_ctlcolor((HDC)w, (HWND)l);
        case WM_COMMAND: self->on_command(LOWORD(w), HIWORD(w)); return 0;
        case WM_MOUSEWHEEL:
            if (self->page_ == 1 && (int)self->skills_.size() > kRowsVisible) {
                int dir = GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
                int ns = std::clamp(self->scroll_ + dir, 0, (int)self->skills_.size() - kRowsVisible);
                if (ns != self->scroll_) { self->scroll_ = ns; self->rebuild_rows(); }
            }
            return 0;
        case WM_SETTINGCHANGE:
            if (l && lstrcmpW((LPCWSTR)l, L"ImmersiveColorSet") == 0 && ui::mode() == "system") self->refresh_theme();
            return 0;
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            if (self->dl_) self->dl_->cancel = true;
            if (instance == self) instance = nullptr;
            ui::set_mode(self->orig_mode_);  // Cancel reverts a previewed theme
            if (self->edit_font_) DeleteObject(self->edit_font_);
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
HWND SettingsWindow::handle() { return Window::instance ? Window::instance->hwnd() : nullptr; }

}  // namespace vc
