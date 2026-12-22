#include "ui/settings.h"

#include <commctrl.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <ctime>
#include <map>
#include <memory>
#include <thread>

#include "agent/history.h"
#include "agent/providers/model_manager.h"
#include "agent/memory.h"
#include "agent/routines.h"
#include "agent/skills.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "tools/builtin.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
#include "tools/registry.h"
#include <shellapi.h>
#include "dictation/dictation.h"
#include "platform/binding_util.h"
#include "platform/hotkey.h"
#include "ui/theme.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
using namespace ui;

enum : int {
    ID_TH_SYS = 90, ID_TH_LIGHT, ID_TH_DARK,
    ID_NAV_SETTINGS = 96, ID_NAV_SKILLS, ID_NAV_CONV, ID_NAV_TOOLS,
    ID_PROVIDER = 100, ID_BASEURL, ID_APIKEY, ID_MODEL, ID_MODELMENU, ID_TEST,
    ID_TIER = 120, ID_DOWNLOAD, ID_DLCANCEL,
    ID_PTT = 140, ID_CORNER, ID_BACKEND, ID_UPDATE, ID_TTS, ID_SUPPRESS, ID_AUTOSTART, ID_HUDMON, ID_SCREENSHOTS,
    ID_BIND_ADD = 150, ID_BIND_RESET, ID_CHIP0 = 152,  // ID_CHIP0 + index (0..2)
    ID_DICT_SET = 156, ID_DICT_CLEAR,
    ID_SAVE = 160,
    ID_GHTOKEN = 162,
    ID_SK_NEW = 200, ID_SK_NAME, ID_SK_DESC, ID_SK_INSTR, ID_SK_SAVE, ID_SK_DELETE,
    ID_CV_TEXT = 210, ID_CV_CLEAR,
    ID_NAV_MEMORY = 220, ID_MEM_FACTS, ID_MEM_SAVE, ID_MEM_ROUTINES,
    ID_ROW0 = 300,   // skill list rows: ID_ROW0 + visible index
    ID_CROW0 = 500,  // conversation list rows
};

const char* kProviderIds[] = {"ollama", "openai", "anthropic", "gemini", "groq", "openrouter", "custom"};
const wchar_t* kProviderLabels[] = {L"Ollama  -  local, free, private", L"OpenAI", L"Anthropic (Claude)", L"Google Gemini  -  free tier",
                                    L"Groq  -  free tier, very fast", L"OpenRouter", L"Custom OpenAI-compatible"};
constexpr int kProviderCount = 7;
const char* kBackendValues[] = {"auto", "cuda", "directml", "cpu"};
constexpr int kRowsVisible = 6, kRowH = 58, kRowPitch = 66;
constexpr int kConvRows = 7, kConvH = 50, kConvPitch = 56;

struct DlState { std::atomic<bool> cancel{false}; };
struct Dropdown { std::vector<std::wstring> items; int sel = 0; };
enum class Surface { Bg, Card };
struct Item { BtnInfo info; Surface surface = Surface::Card; };
struct Label { std::wstring text; RECT r; Style st; bool sub; int page; bool sidebar = false; };
struct Card { RECT r; std::wstring title; int page; };
struct Frame { RECT r; int page; };

class Window {
public:
    Window(HINSTANCE inst, Config cfg, HardwareInfo hw, bool first, std::function<void(const Config&)> on_save,
           platform::HotkeyListener* hotkeys)
        : inst_(inst), cfg_(std::move(cfg)), hw_(std::move(hw)), first_(first), on_save_(std::move(on_save)), hotkeys_(hotkeys) {}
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
    void draw_chip(const DRAWITEMSTRUCT& di);
    LRESULT on_ctlcolor(HDC dc, HWND ctl);
    void on_command(int id, int code);
    // push-to-talk binding control (Controls card)
    void rebuild_chips();
    void on_chip_click(int id);
    void remove_binding(int index);
    void reset_bindings();
    void start_capture(bool add, bool dictation = false);
    void cancel_capture();
    void finish_capture(const platform::Binding& b);
    void update_binding_ui();
    void ensure_hotkeys();
    void on_provider_changed(bool user);
    void set_theme(const std::string& m);
    void refresh_theme();
    void theme_edits();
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
    // tools view (second mode of the Skills page)
    void set_sk_mode(int mode);
    void load_tools();
    void select_tool(int index);
    std::string tools_summary() const;
    void draw_tool_row(const DRAWITEMSTRUCT& di);
    void tools_action(int id);
    int row_total() const { return sk_mode_ ? (int)tools_.size() : (int)skills_.size(); }
    // memory page
    void build_memory(int LX, int total_w);
    void reload_memory();
    void save_memory();
    RECT mem_status_rc_{};
    std::wstring mem_status_;
    bool mem_status_ok_ = true;
    // conversations page
    void build_conversations(int LX, int total_w);
    void reload_convs();
    void rebuild_crows();
    void select_conv(int index);
    void draw_conv_row(const DRAWITEMSTRUCT& di);
    void clear_history();
  public:
    void on_history_changed() { if (page_ == 2) reload_convs(); }
  private:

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
    std::vector<int> page_ids_[4];
    RECT hint_rc_{}, detected_rc_{}, test_rc_{}, dl_rc_{}, title_rc_{}, subtitle_rc_{}, sk_status_rc_{}, sk_list_rc_{};
    static constexpr int SB = 190;  // sidebar width
    int W_ = SB + 980, H_ = 760, LX_ = 0, IW_ = 0;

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
    int sk_mode_ = 0, sel_tool_ = -1;  // 0 = skills, 1 = tools
    std::vector<tools::ToolInfo> tools_;
    std::vector<nlohmann::json> manifests_;
    size_t sk_card_left_ = 0, sk_card_right_ = 0, sk_lbl_[3] = {0, 0, 0}, sk_tip_ = 0;
    bool new_mode_ = false;
    std::wstring sk_status_;
    bool sk_status_ok_ = true;

    // push-to-talk binding control
    platform::HotkeyListener* hotkeys_ = nullptr;
    std::unique_ptr<platform::HotkeyListener> owned_hotkeys_;
    std::shared_ptr<std::atomic<bool>> life_ = std::make_shared<std::atomic<bool>>(true);
    std::vector<platform::Binding> bindings_;
    std::vector<int> chip_ids_;
    int sel_binding_ = 0;
    bool capturing_ = false;
    bool capture_add_ = false;
    bool capture_dict_ = false;                // the running capture is for the dictation binding
    std::vector<platform::Binding> dictation_;  // at most one; empty = dictation off
    int capture_index_ = 0;
    int capture_gen_ = 0;
    std::wstring capture_status_;
    int bind_x_ = 0, bind_y_ = 182, bind_w_ = 0;
    RECT bind_warn_rc_{};

    // conversations
    std::vector<history::Entry> convs_;
    std::vector<int> crow_ids_;
    int sel_conv_ = -1, conv_scroll_ = 0;
    std::wstring conv_meta_;
    bool conv_failed_ = false;
    RECT conv_list_rc_{}, conv_meta_rc_{};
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
    const int M = 28, GAP = 24, PAD = 20;
    const int CW = (980 - 2 * M - GAP) / 2;
    const int LX = SB + M, RX = LX + CW + GAP;
    LX_ = LX;
    IW_ = CW - 2 * PAD;

    // ---- sidebar (global)
    build_page_ = -1;
    title_rc_ = R(SB + M, 20, 640, 34);
    subtitle_rc_ = R(SB + M, 56, 700, 20);
    add_button(ID_NAV_SETTINGS, BtnKind::Nav, L"Settings", 16, 88, SB - 32, 42, Surface::Card);
    add_button(ID_NAV_SKILLS, BtnKind::Nav, L"Skills", 16, 136, SB - 32, 42, Surface::Card);
    add_button(ID_NAV_TOOLS, BtnKind::Nav, L"Tools", 16, 184, SB - 32, 42, Surface::Card);
    add_button(ID_NAV_CONV, BtnKind::Nav, L"Conversations", 16, 232, SB - 32, 42, Surface::Card);
    add_button(ID_NAV_MEMORY, BtnKind::Nav, L"Memory", 16, 280, SB - 32, 42, Surface::Card);
    items_[ID_NAV_SETTINGS].info.icon = 0;
    items_[ID_NAV_SKILLS].info.icon = 1;
    items_[ID_NAV_CONV].info.icon = 2;
    items_[ID_NAV_TOOLS].info.icon = 3;
    items_[ID_NAV_SETTINGS].info.selected = true;
    {
        int sw = (SB - 32 - 8) / 3;
        add_button(ID_TH_SYS, BtnKind::Segment, L"Auto", 16, H_ - 74, sw, 30, Surface::Card);
        add_button(ID_TH_LIGHT, BtnKind::Segment, L"Light", 16 + sw + 4, H_ - 74, sw, 30, Surface::Card);
        add_button(ID_TH_DARK, BtnKind::Segment, L"Dark", 16 + 2 * (sw + 4), H_ - 74, sw, 30, Surface::Card);
        add_label(L"Theme", 20, H_ - 100, 100, 16);
        labels_.back().sidebar = true;
    }
    items_[ID_TH_SYS].info.selected = theme_choice_ == "system";
    items_[ID_TH_LIGHT].info.selected = theme_choice_ == "light";
    items_[ID_TH_DARK].info.selected = theme_choice_ == "dark";

    build_page_ = 0;
    build_general(LX, RX, CW, PAD);
    // footer buttons belong to the Settings page only
    hint_rc_ = R(SB + M, H_ - 58, 560, 36);
    add_button(ID_SAVE, BtnKind::Primary, first_ ? L"Finish setup" : L"Save", W_ - M - 140, H_ - 62, 140, 40, Surface::Bg);
    add_button(IDCANCEL, BtnKind::Secondary, L"Cancel", W_ - M - 140 - 12 - 110, H_ - 62, 110, 40, Surface::Bg);
    build_page_ = 1;
    build_skills(LX, RX, CW, PAD);
    build_page_ = 2;
    build_conversations(LX, 924);
    build_page_ = 3;
    build_memory(LX, 924);
    build_page_ = -1;

    theme_edits();
    show_page(0);
    on_provider_changed(false);
}

void Window::show_page(int p) {
    if (p != 0 && capturing_) cancel_capture();
    page_ = p;
    for (int pg = 0; pg < 4; ++pg)
        for (int id : page_ids_[pg]) ShowWindow(GetDlgItem(hwnd_, id), pg == p ? SW_SHOW : SW_HIDE);
    for (int id : row_ids_) ShowWindow(GetDlgItem(hwnd_, id), p == 1 ? SW_SHOW : SW_HIDE);
    for (int id : crow_ids_) ShowWindow(GetDlgItem(hwnd_, id), p == 2 ? SW_SHOW : SW_HIDE);
    if (p == 0) {
        // keep the download/cancel pair consistent
        bool busy = dl_ && !dl_->cancel.load() && dl_permille_ >= 0;
        ShowWindow(GetDlgItem(hwnd_, ID_DLCANCEL), busy ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), busy ? SW_HIDE : SW_SHOW);
    } else if (p == 1) {
        if (sk_mode_) { load_tools(); rebuild_rows(); select_tool(tools_.empty() ? -1 : std::clamp(sel_tool_, 0, (int)tools_.size() - 1)); }
        else reload_skills();
    } else if (p == 2) {
        reload_convs();
    } else {
        reload_memory();
    }
    items_[ID_NAV_MEMORY].info.selected = p == 3;
    items_[ID_NAV_SETTINGS].info.selected = p == 0;
    items_[ID_NAV_SKILLS].info.selected = p == 1 && sk_mode_ == 0;
    items_[ID_NAV_TOOLS].info.selected = p == 1 && sk_mode_ == 1;
    items_[ID_NAV_CONV].info.selected = p == 2;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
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
    cards_.push_back({R(RX, 96, CW, 476), L"Controls", 0});
    // push-to-talk binding control: label + action buttons on one row, chips below, warnings under them
    add_label(L"Push-to-talk", RX + PAD, 152, 118, 16);
    {
        const int row_y = 144, gap = 8, reset_w = 132, add_w = 56, change_w = 82;
        int bx = RX + PAD + IW;
        bx -= reset_w; add_button(ID_BIND_RESET, BtnKind::Secondary, L"Reset to default", bx, row_y, reset_w, 32);
        bx -= gap + add_w; add_button(ID_BIND_ADD, BtnKind::Secondary, L"Add", bx, row_y, add_w, 32);
        bx -= gap + change_w; add_button(ID_PTT, BtnKind::Secondary, L"Change", bx, row_y, change_w, 32);
    }
    bind_x_ = RX + PAD;
    bind_y_ = 182;
    bind_w_ = IW;
    bind_warn_rc_ = R(RX + PAD, 218, IW, 52);
    bindings_ = platform::Binding::parse_list(cfg_.ptt_bindings);
    if (bindings_.empty()) bindings_ = platform::Binding::parse_list("mouse:x1");
    if ((int)bindings_.size() > 3) bindings_.resize(3);
    sel_binding_ = 0;
    rebuild_chips();
    // dictation binding: one button showing it (click to set) and Clear
    add_label(L"Dictation", RX + PAD, 278, 110, 16);
    dictation_ = platform::Binding::parse_list(cfg_.dictation_bindings);
    if (dictation_.size() > 1) dictation_.resize(1);
    add_button(ID_DICT_SET, BtnKind::Secondary, L"", RX + PAD + 118, 270, IW - 118 - 72, 32);
    add_button(ID_DICT_CLEAR, BtnKind::Secondary, L"Clear", RX + PAD + IW - 64, 270, 64, 32);

    ry = 310;
    {   // HUD position and monitor share one row
        int half = (IW - 12) / 2;
        add_dropdown(ID_CORNER, L"HUD position", {L"Bottom right", L"Bottom left"}, cfg_.corner == "bottom_left" ? 1 : 0, RX + PAD, ry, half);
        add_dropdown(ID_HUDMON, L"HUD monitor", {L"Main monitor", L"Monitor of the active window"}, cfg_.hud_monitor == "active" ? 1 : 0,
                     RX + PAD + half + 12, ry, half);
    }
    ry += 60;
    int bsel = 0;
    for (int i = 0; i < 4; ++i) if (cfg_.backend_override == kBackendValues[i]) bsel = i;
    add_dropdown(ID_BACKEND, L"Speech engine", {L"Auto-detect  (recommended)", L"NVIDIA GPU  (CUDA)", L"AMD / Intel GPU  (DirectML)", L"CPU only"}, bsel,
                 RX + PAD, ry, IW);
    detected_rc_ = R(RX + PAD + 110, ry, IW - 110, 16);
    {
        std::string gpu = hw_.best() ? hw_.best()->name : "no GPU detected";
        labels_.push_back({widen("Detected: " + gpu), detected_rc_, Style::Small, true, 0});
    }
    ry += 60;
    add_dropdown(ID_UPDATE, L"Updates", {L"Install updates automatically", L"Notify me only", L"Never check"},
                 cfg_.update_mode == "notify" ? 1 : cfg_.update_mode == "off" ? 2 : 0, RX + PAD, ry, IW);
    ry += 60;
    add_toggle(ID_TTS, L"Speak answers aloud", cfg_.tts_enabled, RX + PAD, ry, (IW - 12) / 2);
    add_toggle(ID_AUTOSTART, L"Start with Windows", cfg_.autostart, RX + PAD + (IW - 12) / 2 + 12, ry, (IW - 12) / 2);
    ry += 34;
    add_toggle(ID_SUPPRESS, L"Block default action while held", cfg_.suppress_default_action, RX + PAD, ry, IW);
    update_binding_ui();

    // ---- right: privacy card (kept directly under the controls card)
    int py = 96 + 476 + 8;
    cards_.push_back({R(RX, py, CW, 112), L"Privacy", 0});
    add_label(L"Speech is processed on your PC. A cloud AI receives your transcript and tool results, including text read from "
              L"the screen.",
              RX + PAD, py + 42, IW, 34, Style::Small, true);
    add_toggle(ID_SCREENSHOTS, L"Send screenshot images to cloud AI", cfg_.send_screenshots_to_cloud, RX + PAD, py + 76, IW);
    // For private repositories (git_pull, ci_status). Kept in Credential Manager, never in config.json or logs.
    add_edit(ID_GHTOKEN, "", RX + PAD + 90, py + 13, IW - 90, 28, true);
    const wchar_t* gh_cue = secrets::has_key("github") ? L"GitHub token saved ('remove' deletes it)" : L"GitHub token (private repos, optional)";
    SendDlgItemMessageW(hwnd_, ID_GHTOKEN, EM_SETCUEBANNER, FALSE, (LPARAM)gh_cue);
}

void Window::build_skills(int LX, int RX, int CW, int PAD) {
    const int IW = CW - 2 * PAD;
    // ---- left: skill list
    cards_.push_back({R(LX, 96, CW, 570), L"Your skills", 1});
    sk_card_left_ = cards_.size() - 1;
    sk_list_rc_ = R(LX + PAD, 96 + 54, IW, kRowsVisible * kRowPitch);
    add_button(ID_SK_NEW, BtnKind::Primary, L"+  New skill", LX + PAD, 96 + 570 - PAD - 38, IW, 38);

    // ---- right: details
    cards_.push_back({R(RX, 96, CW, 570), L"Skill details", 1});
    sk_card_right_ = cards_.size() - 1;
    int ry = 96 + 54;
    add_label(L"Name", RX + PAD, ry, IW, 16);
    sk_lbl_[0] = labels_.size() - 1;
    add_edit(ID_SK_NAME, "", RX + PAD, ry + 20, IW);
    ry += 66;
    add_label(L"When it applies (one sentence)", RX + PAD, ry, IW, 16);
    sk_lbl_[1] = labels_.size() - 1;
    add_edit(ID_SK_DESC, "", RX + PAD, ry + 20, IW);
    ry += 66;
    add_label(L"Instructions for the assistant", RX + PAD, ry, IW, 16);
    sk_lbl_[2] = labels_.size() - 1;
    add_edit(ID_SK_INSTR, "", RX + PAD, ry + 20, IW, 196, false, true);
    ry += 20 + 196 + 10;
    sk_status_rc_ = R(RX + PAD, ry, IW, 34);
    add_button(ID_SK_DELETE, BtnKind::Secondary, L"Delete", RX + PAD + IW - 130 - 10 - 100, 96 + 570 - PAD - 38, 100, 38);
    add_button(ID_SK_SAVE, BtnKind::Primary, L"Save skill", RX + PAD + IW - 130, 96 + 570 - PAD - 38, 130, 38);
    add_label(L"Tip: say \"create a skill that...\" and the assistant writes one for you (while Create skill is switched on).", RX + PAD,
              96 + 570 - PAD - 38 - 50, IW, 36, Style::Small, true);
    sk_tip_ = labels_.size() - 1;
}

// ------------------------------------------------------------------------------------------ binding control
void Window::ensure_hotkeys() {
    if (hotkeys_) return;
    owned_hotkeys_ = platform::make_hotkey_listener();
    if (!owned_hotkeys_) return;
    std::string err;
    if (!owned_hotkeys_->start([](bool, const platform::Binding&) {}, &err)) {
        log("settings: hotkey listener failed to start: %s", err.c_str());
        owned_hotkeys_.reset();
        return;
    }
    hotkeys_ = owned_hotkeys_.get();
}

void Window::rebuild_chips() {
    for (int id : chip_ids_) {
        if (HWND h = GetDlgItem(hwnd_, id)) DestroyWindow(h);
    }
    chip_ids_.clear();
    DWORD vis = page_ == 0 ? WS_VISIBLE : 0;
    if (capturing_ && !capture_dict_) {
        int id = ID_CHIP0;
        HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | vis | WS_TABSTOP | BS_OWNERDRAW, S(bind_x_), S(bind_y_), S(bind_w_), S(34),
                                 hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
        if (b) { enable_hover(b); chip_ids_.push_back(id); page_ids_[0].push_back(id); }
    } else {
        int n = (int)bindings_.size();
        int w = n <= 1 ? std::min(220, bind_w_) : (bind_w_ - 8 * (n - 1)) / n;
        for (int i = 0; i < n; ++i) {
            int id = ID_CHIP0 + i;
            HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | vis | WS_TABSTOP | BS_OWNERDRAW, S(bind_x_ + i * (w + 8)), S(bind_y_),
                                     S(w), S(34), hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
            if (b) { enable_hover(b); chip_ids_.push_back(id); page_ids_[0].push_back(id); }
        }
    }
    inval(R(bind_x_, bind_y_, bind_w_, 36));
}

void Window::on_chip_click(int id) {
    if (capturing_) {
        if (id == ID_CHIP0 && !capture_dict_) cancel_capture();
        return;
    }
    int idx = id - ID_CHIP0;
    if (idx < 0 || idx >= (int)bindings_.size()) return;
    POINT pt;
    GetCursorPos(&pt);
    RECT r;
    GetWindowRect(GetDlgItem(hwnd_, id), &r);
    if (pt.x >= r.right - S(28)) {
        remove_binding(idx);
        return;
    }
    sel_binding_ = idx;
    for (int cid : chip_ids_)
        if (HWND h = GetDlgItem(hwnd_, cid)) InvalidateRect(h, nullptr, FALSE);
    update_binding_ui();
}

void Window::remove_binding(int index) {
    if (index < 0 || index >= (int)bindings_.size()) return;
    bindings_.erase(bindings_.begin() + index);
    if (bindings_.empty()) {
        bindings_ = platform::Binding::parse_list("mouse:x1");
        capture_status_ = L"Reset to the default (Mouse 4 - Back).";
    } else {
        capture_status_.clear();
    }
    sel_binding_ = std::clamp(sel_binding_, 0, (int)bindings_.size() - 1);
    rebuild_chips();
    update_binding_ui();
}

void Window::reset_bindings() {
    if (capturing_) cancel_capture();
    bindings_ = platform::Binding::parse_list("mouse:x1");
    sel_binding_ = 0;
    capture_status_ = L"Reset to the default (Mouse 4 - Back).";
    rebuild_chips();
    update_binding_ui();
}

void Window::start_capture(bool add, bool dictation) {
    if (capturing_) {
        cancel_capture();
        return;
    }
    ensure_hotkeys();
    if (!hotkeys_) {
        capture_status_ = L"Global push-to-talk input is unavailable.";
        inval(bind_warn_rc_);
        return;
    }
    if (bindings_.empty()) bindings_ = platform::Binding::parse_list("mouse:x1");
    capturing_ = true;
    capture_add_ = add;
    capture_dict_ = dictation;
    capture_index_ = add ? -1 : std::clamp(sel_binding_, 0, (int)bindings_.size() - 1);
    capture_status_.clear();
    sel_binding_ = std::clamp(sel_binding_, 0, (int)bindings_.size() - 1);
    const int gen = ++capture_gen_;
    auto life = life_;
    hotkeys_->capture([this, gen, life](const platform::Binding& b) {
        // Called on the hotkey hook thread (or synchronously for an immediate cancel): marshal to the UI thread.
        ui_post([this, gen, life, b] {
            if (!life->load()) return;
            if (gen != capture_gen_ || !capturing_) return;
            finish_capture(b);
        });
    });
    rebuild_chips();
    update_binding_ui();
}

void Window::cancel_capture() {
    if (!capturing_) return;
    ++capture_gen_;  // ignore any callback still in flight
    capturing_ = false;
    if (hotkeys_) hotkeys_->cancel_capture();
    capture_status_ = L"Capture cancelled.";
    rebuild_chips();
    update_binding_ui();
}

void Window::finish_capture(const platform::Binding& b) {
    capturing_ = false;
    ++capture_gen_;
    bool ok = false;
    if (b.valid()) {
        std::string desc = b.describe();
        if (!desc.empty()) {
            if (capture_dict_) {
                dictation_ = {b};
                capture_status_ = L"Dictation: " + widen(desc) + L".";
                ok = true;
            } else if (capture_add_) {
                if ((int)bindings_.size() < 3) {
                    bindings_.push_back(b);
                    sel_binding_ = (int)bindings_.size() - 1;
                    capture_status_ = L"Added " + widen(desc) + L".";
                    ok = true;
                }
            } else if (capture_index_ >= 0 && capture_index_ < (int)bindings_.size()) {
                bindings_[capture_index_] = b;
                sel_binding_ = capture_index_;
                capture_status_ = L"Changed to " + widen(desc) + L".";
                ok = true;
            }
        }
    }
    if (!ok) capture_status_ = L"Capture cancelled.";
    rebuild_chips();
    update_binding_ui();
}

void Window::update_binding_ui() {
    if (HWND b = GetDlgItem(hwnd_, ID_PTT)) {
        set_caption(ID_PTT, capturing_ && !capture_dict_ ? L"Cancel" : L"Change");
        EnableWindow(b, TRUE);
    }
    if (HWND b = GetDlgItem(hwnd_, ID_BIND_ADD)) EnableWindow(b, !capturing_ && (int)bindings_.size() < 3);
    if (HWND b = GetDlgItem(hwnd_, ID_BIND_RESET)) {
        bool is_default = bindings_.size() == 1 && bindings_[0].to_string() == "mouse:x1";
        EnableWindow(b, !capturing_ && !is_default);
    }
    if (GetDlgItem(hwnd_, ID_DICT_SET)) {
        set_caption(ID_DICT_SET, capturing_ && capture_dict_ ? std::wstring(L"Press a key or button... (Esc)")
                                 : dictation_.empty()        ? std::wstring(L"Not set - click to choose")
                                                             : widen(dictation_[0].describe()));
        EnableWindow(GetDlgItem(hwnd_, ID_DICT_CLEAR), !capturing_ && !dictation_.empty());
    }
    inval(bind_warn_rc_);
    for (int cid : chip_ids_)
        if (HWND h = GetDlgItem(hwnd_, cid)) InvalidateRect(h, nullptr, FALSE);
}

// ------------------------------------------------------------------------------------------ painting
void Window::draw_all() {
    const Palette& p = palette();
    cv_.clear(col(p.bg));
    float s = cv_.s();
    RECT client;
    GetClientRect(hwnd_, &client);

    // ---- sidebar
    D2D1_RECT_F side = D2D1::RectF(0, 0, (float)S(SB), (float)client.bottom);
    cv_.fill_round(side, 0, col(p.card));
    cv_.line(side.right - 0.5f, 0, side.right - 0.5f, (float)client.bottom, col(p.border), 1.f);
    cv_.fill_ellipse(36 * s, 40 * s, 15 * s, 15 * s, col(p.accent));
    // mic glyph inside the brand dot: capsule, cradle, stem
    cv_.fill_round(D2D1::RectF(32.8f * s, 31 * s, 39.2f * s, 42 * s), 3.2f, col(p.accent_text));
    float lw2 = 1.4f * s;
    cv_.line(30 * s, 39 * s, 30 * s, 41 * s, col(p.accent_text), lw2);
    cv_.line(30 * s, 41 * s, 33 * s, 44 * s, col(p.accent_text), lw2);
    cv_.line(33 * s, 44 * s, 39 * s, 44 * s, col(p.accent_text), lw2);
    cv_.line(39 * s, 44 * s, 42 * s, 41 * s, col(p.accent_text), lw2);
    cv_.line(42 * s, 41 * s, 42 * s, 39 * s, col(p.accent_text), lw2);
    cv_.line(36 * s, 44 * s, 36 * s, 47 * s, col(p.accent_text), lw2);
    cv_.text(L"VoiceController", D2D1::RectF(60 * s, 24 * s, (float)S(SB) - 8 * s, 44 * s), Style::Bold, col(p.text), Align::Left, true);
    cv_.text(L"v" + widen(VC_VERSION_STRING), D2D1::RectF(60 * s, 43 * s, (float)S(SB) - 8 * s, 58 * s), Style::Small, col(p.sub), Align::Left, true);

    // ---- page title
    static const wchar_t* kTitles[] = {L"Settings", L"Skills", L"Conversations", L"Memory"};
    std::wstring title = (first_ && page_ == 0) ? L"Welcome to VoiceController" : (page_ == 1 && sk_mode_) ? L"Tools" : kTitles[page_];
    std::wstring sub = page_ == 0 ? (first_ ? L"Let's get you set up. You can change all of this later from the tray icon."
                                            : L"Choose your AI, voice and controls.")
                     : page_ == 1 ? (sk_mode_ ? L"Everything the assistant can do: built-in tools, your plugin tools and the tools of your MCP servers." : L"Teach the assistant reusable behaviours. Enabled skills are applied to every request.")
                     : page_ == 2 ? L"Your recent voice commands and what the assistant did with them."
                                  : L"What the assistant remembers about you, and your routines.";
    cv_.text(title, RF(title_rc_), Style::Title, col(p.text), Align::Left, true);
    cv_.text(sub, RF(subtitle_rc_), Style::Subtitle, col(p.sub), Align::Left, true);

    for (auto& c : cards_) {
        if (c.page != page_) continue;
        cv_.fill_round(RF(c.r), 14, col(p.card));
        cv_.stroke_round(RF(c.r), 14, col(p.border));
        cv_.text(c.title, D2D1::RectF((float)c.r.left + 20 * s, (float)c.r.top + 16 * s, (float)c.r.right - 20 * s, (float)c.r.top + 42 * s),
                 Style::H2, col(p.text), Align::Left, true);
    }
    for (auto& l : labels_) {
        if (!l.sidebar && l.page >= 0 && l.page != page_) continue;
        bool wrap = l.st == Style::Small && (l.r.bottom - l.r.top) > S(20);
        Align al = l.text.rfind(L"Detected:", 0) == 0 ? Align::Right : Align::Left;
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
        {   // binding status line + warnings under the binding control
            float bx = (float)bind_warn_rc_.left, bw = (float)(bind_warn_rc_.right - bind_warn_rc_.left);
            float by = (float)bind_warn_rc_.top, bb = (float)bind_warn_rc_.bottom, yy = by;
            if (!capture_status_.empty()) {
                cv_.text(capture_status_, D2D1::RectF(bx, yy, bx + bw, yy + 16 * s), Style::Small, col(p.sub), Align::Left, false, true);
                yy += 16 * s;
            }
            auto lines = binding_warning_lines(bindings_, toggles_[ID_SUPPRESS], dictation_);
            if (!lines.empty() && yy < bb) {
                std::wstring wt;
                for (size_t i = 0; i < lines.size(); ++i) {
                    if (i) wt += L"\n";
                    wt += widen(lines[i]);
                }
                cv_.text(wt, D2D1::RectF(bx, yy, bx + bw, bb), Style::Small, col(p.danger), Align::Left, false, true);
            }
        }
        cv_.text(first_ ? L"Your choices are saved when you finish setup." : L"Changes are applied when you click Save.", RF(hint_rc_), Style::Small,
                 col(p.sub), Align::Left, true);
    } else if (page_ == 1) {
        if (row_total() == 0) cv_.text(sk_mode_ ? L"No tools found." : L"No skills yet.", RF(sk_list_rc_), Style::Body, col(p.sub), Align::Left, false, false);
        if (!sk_status_.empty()) cv_.text(sk_status_, RF(sk_status_rc_), Style::Small, col(sk_status_ok_ ? p.ok : p.danger), Align::Left, false, true);
        if (row_total() > kRowsVisible) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%d-%d of %d  (scroll for more)", scroll_ + 1, std::min(row_total(), scroll_ + kRowsVisible), row_total());
            cv_.text(widen(buf), D2D1::RectF((float)sk_list_rc_.left, (float)sk_list_rc_.bottom - 2 * s, (float)sk_list_rc_.right, (float)sk_list_rc_.bottom + 18 * s),
                     Style::Small, col(p.sub), Align::Left, false, false);
        }
    } else if (page_ == 3) {
        if (!mem_status_.empty())
            cv_.text(mem_status_, RF(mem_status_rc_), Style::Small, col(mem_status_ok_ ? p.ok : p.danger), Align::Left, false, true);
        cv_.text(L"Stored only on this PC. Passwords and keys are never saved.", RF(hint_rc_), Style::Small, col(p.sub), Align::Left, true);
    } else {
        if (convs_.empty())
            cv_.text(L"No conversations yet.\nHold your push-to-talk button, speak a command and release.", RF(conv_list_rc_), Style::Body, col(p.sub), Align::Left, false, true);
        else if ((int)convs_.size() > kConvRows) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%d-%d of %d  (scroll for more)", conv_scroll_ + 1, std::min((int)convs_.size(), conv_scroll_ + kConvRows), (int)convs_.size());
            cv_.text(widen(buf), D2D1::RectF((float)conv_list_rc_.left, (float)conv_list_rc_.bottom - 2 * s, (float)conv_list_rc_.right, (float)conv_list_rc_.bottom + 18 * s),
                     Style::Small, col(p.sub), Align::Left, false, false);
        }
        if (!conv_meta_.empty()) cv_.text(conv_meta_, RF(conv_meta_rc_), Style::Small, col(conv_failed_ ? p.danger : p.sub), Align::Left, true);
        cv_.text(L"Stored only on this PC. The last 200 conversations are kept.", RF(hint_rc_), Style::Small, col(p.sub), Align::Left, true);
    }
    if (page_ == 1) cv_.text(sk_mode_ ? L"This list is read-only. Plugin tools can be deleted here." : L"Skills are saved with the Save skill button.", RF(hint_rc_), Style::Small, col(p.sub), Align::Left, true);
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
    if (sk_mode_) { draw_tool_row(di); return; }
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

void Window::draw_chip(const DRAWITEMSTRUCT& di) {
    const Palette& p = palette();
    RECT rc = di.rcItem;
    float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top), s = bcv_.s();
    if (!bcv_.begin(di.hDC, rc)) return;
    bcv_.clear(col(p.card));
    D2D1_RECT_F r = D2D1::RectF(0, 0, w, h);
    bool hover = is_hovered(di.hwndItem);
    if (capturing_) {
        bcv_.fill_round(r, 10, col(p.input_bg));
        bcv_.stroke_round(r, 10, col(p.accent), 1.6f);
        bcv_.text(L"Press a key or mouse button... (Esc to cancel)", D2D1::RectF(12 * s, 0, w - 12 * s, h), Style::Small, col(p.text),
                  Align::Left, true);
    } else {
        int idx = (int)di.CtlID - ID_CHIP0;
        bool sel = idx == sel_binding_;
        bcv_.fill_round(r, 10, col(hover || sel ? p.hover_fill : p.input_bg));
        bcv_.stroke_round(r, 10, col(sel ? p.accent : p.input_border), sel ? 1.6f : 1.f);
        float xw = 26 * s;
        std::string desc = idx >= 0 && idx < (int)bindings_.size() ? bindings_[idx].describe() : std::string();
        bcv_.text(widen(desc), D2D1::RectF(10 * s, 0, w - xw, h), Style::Small, col(p.text), Align::Left, true);
        float cx = w - xw / 2 - 1 * s, cy = h / 2, q = 4 * s;
        D2D1_COLOR_F xc = col(hover ? p.text : p.sub);
        bcv_.line(cx - q, cy - q, cx + q, cy + q, xc, 1.5f * s);
        bcv_.line(cx - q, cy + q, cx + q, cy - q, xc, 1.5f * s);
    }
    bcv_.end();
}

void Window::draw_item(const DRAWITEMSTRUCT& di) {
    int id = (int)di.CtlID;
    if (id >= ID_CHIP0 && id < ID_CHIP0 + 3) { draw_chip(di); return; }
    if (id >= ID_CROW0) { draw_conv_row(di); return; }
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

void Window::theme_edits() {
    for (int id : {ID_SK_INSTR, ID_CV_TEXT, ID_MEM_FACTS, ID_MEM_ROUTINES})
        if (HWND e = GetDlgItem(hwnd_, id)) SetWindowTheme(e, is_dark() ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

void Window::refresh_theme() {
    apply_window_theme(hwnd_);
    theme_edits();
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
    if (std::string gh = text_of(ID_GHTOKEN); !gh.empty()) secrets::set_key("github", to_lower(gh) == "remove" ? "" : gh);
    c.ptt_bindings = platform::Binding::list_to_string(bindings_);
    if (c.ptt_bindings.empty()) c.ptt_bindings = "mouse:x1";
    c.dictation_bindings = platform::Binding::list_to_string(dictation_);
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
    c.send_screenshots_to_cloud = toggles_[ID_SCREENSHOTS];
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
    scroll_ = std::clamp(scroll_, 0, std::max(0, row_total() - kRowsVisible));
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
    int n = std::min(kRowsVisible, row_total() - scroll_);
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
    if (sk_mode_) {
        int ti = scroll_ + (id - ID_ROW0);
        if (ti >= 0 && ti < (int)tools_.size()) select_tool(ti);
        return;
    }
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

// ------------------------------------------------------------------------------------------ conversations page
void Window::build_conversations(int LX, int total_w) {
    const int PAD = 20, LW = 380, GAP = 24;
    const int RX = LX + LW + GAP, RW = total_w - LW - GAP;
    cards_.push_back({R(LX, 96, LW, 570), L"History", 2});
    conv_list_rc_ = R(LX + PAD, 96 + 54, LW - 2 * PAD, kConvRows * kConvPitch);
    add_button(ID_CV_CLEAR, BtnKind::Secondary, L"Clear history", LX + PAD, 96 + 570 - PAD - 38, LW - 2 * PAD, 38);

    cards_.push_back({R(RX, 96, RW, 570), L"Conversation", 2});
    conv_meta_rc_ = R(RX + PAD, 96 + 48, RW - 2 * PAD, 22);
    add_edit(ID_CV_TEXT, "", RX + PAD, 96 + 78, RW - 2 * PAD, 570 - 78 - PAD, false, true);
    SendMessageW(GetDlgItem(hwnd_, ID_CV_TEXT), EM_SETREADONLY, TRUE, 0);
}

void Window::reload_convs() {
    convs_ = history::load();
    std::reverse(convs_.begin(), convs_.end());  // newest first
    conv_scroll_ = std::clamp(conv_scroll_, 0, std::max(0, (int)convs_.size() - kConvRows));
    if (sel_conv_ >= (int)convs_.size()) sel_conv_ = -1;
    if (sel_conv_ < 0 && !convs_.empty()) sel_conv_ = 0;
    rebuild_crows();
    select_conv(sel_conv_);
    EnableWindow(GetDlgItem(hwnd_, ID_CV_CLEAR), !convs_.empty());
}

void Window::rebuild_crows() {
    for (int id : crow_ids_) DestroyWindow(GetDlgItem(hwnd_, id));
    crow_ids_.clear();
    int n = std::min(kConvRows, (int)convs_.size() - conv_scroll_);
    for (int i = 0; i < n; ++i) {
        int id = ID_CROW0 + i;
        HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | (page_ == 2 ? WS_VISIBLE : 0) | WS_TABSTOP | BS_OWNERDRAW, S(LX_ + 20),
                                 S(96 + 54 + i * kConvPitch), S(340), S(kConvH), hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
        enable_hover(b);
        crow_ids_.push_back(id);
    }
    inval(R(0, 96, W_, 600));
}

void Window::select_conv(int index) {
    sel_conv_ = index;
    std::wstring text;
    conv_meta_.clear();
    conv_failed_ = false;
    if (index >= 0 && index < (int)convs_.size()) {
        const auto& e = convs_[index];
        std::string t = "You said\r\n  \"" + e.transcript + "\"\r\n";
        if (!e.tools.empty()) {
            t += "\r\nWhat the assistant did\r\n";
            int n = 1;
            for (auto& s : e.tools) {
                t += "  " + std::to_string(n++) + ". " + s.summary + "\r\n";
                if (!s.result.empty()) t += "      -> " + s.result + "\r\n";
            }
        }
        t += e.ok() ? "\r\nAnswer\r\n  " + e.answer + "\r\n" : "\r\nError\r\n  " + e.error + "\r\n";
        // convert bare \n inside tool results / answers to CRLF for the edit control
        std::string fixed;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '\n' && (i == 0 || t[i - 1] != '\r')) fixed += '\r';
            fixed += t[i];
        }
        text = widen(fixed);
        char meta[200];
        snprintf(meta, sizeof(meta), "%s   -   %.1f s   -   %s%s%s", history::format_time(e.timestamp, (long long)std::time(nullptr)).c_str(),
                 e.duration_ms / 1000.0, e.provider.c_str(), e.model.empty() ? "" : " / ", e.model.c_str());
        conv_meta_ = widen(meta);
        conv_failed_ = !e.ok();
    } else {
        text = L"Select a conversation on the left to see the details.";
    }
    SetWindowTextW(GetDlgItem(hwnd_, ID_CV_TEXT), text.c_str());
    inval(conv_meta_rc_);
    for (int id : crow_ids_) InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
}

void Window::draw_conv_row(const DRAWITEMSTRUCT& di) {
    const Palette& p = palette();
    int idx = conv_scroll_ + ((int)di.CtlID - ID_CROW0);
    if (idx < 0 || idx >= (int)convs_.size()) return;
    const auto& e = convs_[idx];
    bool sel = idx == sel_conv_, hover = is_hovered(di.hwndItem);
    RECT rc = di.rcItem;
    float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top), s = bcv_.s();
    if (!bcv_.begin(di.hDC, rc)) return;
    bcv_.clear(col(p.card));
    D2D1_RECT_F r = D2D1::RectF(0, 0, w, h);
    bcv_.fill_round(r, 10, col(sel || hover ? p.hover_fill : p.input_bg));
    bcv_.stroke_round(r, 10, col(sel ? p.accent : p.input_border), sel ? 1.6f : 1.f);
    bcv_.fill_ellipse(w - 16 * s, h / 2, 4.5f * s, 4.5f * s, col(e.ok() ? p.ok : p.danger));
    bcv_.text(widen(e.transcript), D2D1::RectF(14 * s, 7 * s, w - 34 * s, 27 * s), Style::Bold, col(p.text), Align::Left, true);
    char sub[96];
    snprintf(sub, sizeof(sub), "%s   -   %d step%s", history::format_time(e.timestamp, (long long)std::time(nullptr)).c_str(), (int)e.tools.size(),
             e.tools.size() == 1 ? "" : "s");
    bcv_.text(widen(sub), D2D1::RectF(14 * s, 28 * s, w - 34 * s, h - 6 * s), Style::Small, col(p.sub), Align::Left, true);
    bcv_.end();
}

void Window::clear_history() {
    if (MessageBoxW(hwnd_, L"Delete all saved conversations?", L"VoiceController", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    history::clear();
    sel_conv_ = -1;
    conv_scroll_ = 0;
    reload_convs();
}

// ------------------------------------------------------------------------------------------ memory page
void Window::build_memory(int LX, int total_w) {
    const int PAD = 20, half = (total_w - 24) / 2, RX = LX + half + 24, IW = half - 2 * PAD;
    cards_.push_back({R(LX, 96, half, 570), L"Remembered facts (one per line)", 3});
    add_edit(ID_MEM_FACTS, "", LX + PAD, 96 + 54, IW, 420, false, true);
    mem_status_rc_ = R(LX + PAD, 96 + 54 + 428, IW - 140, 36);
    add_button(ID_MEM_SAVE, BtnKind::Primary, L"Save memory", LX + PAD + IW - 130, 96 + 570 - PAD - 38, 130, 38);
    cards_.push_back({R(RX, 96, half, 570), L"Routines", 3});
    add_edit(ID_MEM_ROUTINES, "", RX + PAD, 96 + 54, IW, 420, false, true);
    SendMessageW(GetDlgItem(hwnd_, ID_MEM_ROUTINES), EM_SETREADONLY, TRUE, 0);
    add_label(L"Say \"create a routine called...\" to add or change one, or \"delete the ... routine\".", RX + PAD, 96 + 54 + 430, IW, 36,
              Style::Small, true);
}

static std::string crlf(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

void Window::reload_memory() {
    std::string facts;
    for (auto& f : memory::load()) facts += f.text + "\n";
    set_edit(ID_MEM_FACTS, crlf(facts));
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    std::string text;
    for (auto& r : routines::load()) text += routines::describe(r, reg) + "\n\n";
    set_edit(ID_MEM_ROUTINES, crlf(text.empty() ? "No routines yet." : text));
    mem_status_.clear();
    inval(mem_status_rc_);
}

void Window::save_memory() {
    HWND e = GetDlgItem(hwnd_, ID_MEM_FACTS);
    std::wstring buf((size_t)GetWindowTextLengthW(e) + 1, L'\0');
    buf.resize((size_t)GetWindowTextW(e, buf.data(), (int)buf.size()));
    std::vector<std::string> lines;
    std::string all = narrow(buf);
    for (size_t start = 0; start <= all.size();) {
        size_t nl = all.find('\n', start);
        if (nl == std::string::npos) nl = all.size();
        lines.push_back(trim(all.substr(start, nl - start)));
        start = nl + 1;
    }
    std::string err;
    bool ok = memory::replace_all(lines, &err);
    if (ok) reload_memory();
    mem_status_ok_ = ok;
    mem_status_ = ok ? L"Saved." : widen(err);
    inval(mem_status_rc_);
}

// ------------------------------------------------------------------------------------------ tools view (Skills page, 2nd mode)
std::function<void()> g_tools_changed;  // set by the app: reload plugin tools into the live registry

void Window::set_sk_mode(int m) {
    sk_mode_ = m;
    scroll_ = 0;
    if (m == 1) {
        new_mode_ = false;
        cards_[sk_card_left_].title = L"Tools";
        cards_[sk_card_right_].title = L"Tool details";
        labels_[sk_lbl_[0]].text = L"Name";
        labels_[sk_lbl_[1]].text = L"What it does";
        labels_[sk_lbl_[2]].text = L"Details";
        labels_[sk_tip_].text = L"Tip: say \"create a tool that...\" and the assistant writes a plugin tool for you (needs the Create tool skill).";
        set_caption(ID_SK_NEW, L"Open tools folder");
        set_caption(ID_SK_SAVE, L"Reload tools");
        set_caption(ID_SK_DELETE, L"Delete tool");
        load_tools();
        rebuild_rows();
        select_tool(tools_.empty() ? -1 : std::clamp(sel_tool_, 0, (int)tools_.size() - 1));
    } else {
        cards_[sk_card_left_].title = L"Your skills";
        cards_[sk_card_right_].title = L"Skill details";
        labels_[sk_lbl_[0]].text = L"Name";
        labels_[sk_lbl_[1]].text = L"When it applies (one sentence)";
        labels_[sk_lbl_[2]].text = L"Instructions for the assistant";
        labels_[sk_tip_].text = L"Tip: say \"create a skill that...\" and the assistant writes one for you (while Create skill is switched on).";
        set_caption(ID_SK_NEW, L"+  New skill");
        set_caption(ID_SK_SAVE, L"Save skill");
        set_caption(ID_SK_DELETE, L"Delete");
        EnableWindow(GetDlgItem(hwnd_, ID_SK_NEW), TRUE);
        reload_skills();
    }
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void Window::load_tools() {
    // A private registry gives the full, current tool list (built-ins + plugin manifests) without touching the live one.
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    plugins::load_into(reg);
    tools_ = reg.list();
    for (auto& t : mcp::snapshot().tools) tools_.push_back(t);  // from the running app's MCP servers
    manifests_ = plugins::list_manifests();
    auto rank = [](const tools::ToolInfo& t) { return t.source == "builtin" ? 0 : t.source == "plugin" ? 1 : 2; };
    std::stable_sort(tools_.begin(), tools_.end(),  // built-ins first, then plugins, then MCP servers
                     [&](const tools::ToolInfo& a, const tools::ToolInfo& b) { return rank(a) < rank(b); });
}

static std::string tier_text(tools::Tier t) {
    switch (t) {
    case tools::Tier::Safe: return "safe (runs immediately)";
    case tools::Tier::Moderate: return "moderate (runs immediately and shows on the HUD)";
    default: return "confirm (asks you to Allow before every call)";
    }
}

static std::string describe_tool(const tools::ToolInfo& t, const std::vector<nlohmann::json>& manifests) {
    std::string s = "Parameters\r\n";
    const auto& props = t.parameters.contains("properties") ? t.parameters["properties"] : nlohmann::json::object();
    std::vector<std::string> required;
    if (t.parameters.contains("required") && t.parameters["required"].is_array())
        for (auto& r : t.parameters["required"]) if (r.is_string()) required.push_back(r.get<std::string>());
    if (!props.is_object() || props.empty()) s += "  (none)\r\n";
    else
        for (auto it = props.begin(); it != props.end(); ++it) {
            bool req = std::find(required.begin(), required.end(), it.key()) != required.end();
            s += "  " + it.key() + " (" + it.value().value("type", "any") + (req ? ", required" : "") + ")";
            std::string d = it.value().value("description", "");
            if (!d.empty()) s += " - " + d;
            s += "\r\n";
        }
    s += "\r\nSafety tier: " + tier_text(t.tier) + "\r\n";
    if (!t.available) s += "Currently hidden from the assistant (its skill is switched off).\r\n";
    if (t.source == "builtin") {
        s += "\r\nSource: built-in (part of the app).\r\n";
        return s;
    }
    if (t.source == "mcp") {
        s += "\r\nSource: MCP server, configured in " + narrow(mcp::config_path().wstring()) + "\r\n";
        return s;
    }
    s += "\r\nSource: plugin, file " + narrow((plugins::tools_dir() / (t.name + ".json")).wstring()) + "\r\n";
    for (auto& m : manifests) {
        if (m.value("name", "") != t.name || !m.contains("run")) continue;
        const auto& run = m["run"];
        s += "\r\nHow it runs (" + run.value("type", "?") + ")\r\n";
        if (run.contains("command") && run["command"].is_object())
            for (auto it = run["command"].begin(); it != run["command"].end(); ++it) s += "  " + it.key() + ": " + it.value().dump() + "\r\n";
        if (run.contains("script") && run["script"].is_object()) {
            s += "  language: " + run["script"].value("language", "?") + "\r\n";
            std::string src = run["script"].value("source", "");
            if (src.size() > 800) src = src.substr(0, 800) + "...";
            std::string fixed;
            for (char c : src) { if (c == '\n') fixed += "\r\n  "; else if (c != '\r') fixed += c; }
            s += "  " + fixed + "\r\n";
        }
        break;
    }
    return s;
}

static bool mcp_healthy() {
    auto snap = mcp::snapshot();
    for (auto& m : snap.servers) if (m.state == "error") return false;
    return snap.config_errors.empty();
}

// Counts per source plus anything wrong with the MCP servers (a failed server has no rows of its own).
std::string Window::tools_summary() const {
    int builtin = 0, plugin = 0, external = 0;
    for (auto& x : tools_) (x.source == "builtin" ? builtin : x.source == "plugin" ? plugin : external)++;
    std::string s = std::to_string(builtin) + " built-in, " + std::to_string(plugin) + " plugin and " + std::to_string(external) + " MCP tool(s).";
    auto snap = mcp::snapshot();
    for (auto& e : snap.config_errors) s += " mcp.json: " + e + ".";
    for (auto& m : snap.servers) {
        if (m.state == "connecting") s += " MCP server " + m.name + " is still connecting (press Reload tools).";
        else if (m.state == "error") s += " MCP server " + m.name + " failed: " + m.message + ".";
    }
    return s;
}

void Window::select_tool(int index) {
    sel_tool_ = index;
    bool valid = index >= 0 && index < (int)tools_.size();
    const tools::ToolInfo* t = valid ? &tools_[index] : nullptr;
    set_edit(ID_SK_NAME, t ? t->name : "");
    set_edit(ID_SK_DESC, t ? t->description : "");
    set_edit(ID_SK_INSTR, t ? describe_tool(*t, manifests_) : "");
    for (int id : {ID_SK_NAME, ID_SK_DESC, ID_SK_INSTR}) {
        SendMessageW(GetDlgItem(hwnd_, id), EM_SETREADONLY, TRUE, 0);
        EnableWindow(GetDlgItem(hwnd_, id), t != nullptr);
    }
    EnableWindow(GetDlgItem(hwnd_, ID_SK_DELETE), t && t->source == "plugin");
    EnableWindow(GetDlgItem(hwnd_, ID_SK_SAVE), TRUE);
    EnableWindow(GetDlgItem(hwnd_, ID_SK_NEW), TRUE);
    set_skill_status(widen(tools_summary()), mcp_healthy());
    for (auto& [id, f] : frames_) if (f.page == 1) inval(f.r);
    for (int id : row_ids_) InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
}

void Window::draw_tool_row(const DRAWITEMSTRUCT& di) {
    const Palette& p = palette();
    int idx = scroll_ + ((int)di.CtlID - ID_ROW0);
    if (idx < 0 || idx >= (int)tools_.size()) return;
    const auto& t = tools_[idx];
    bool sel = idx == sel_tool_, hover = is_hovered(di.hwndItem);
    RECT rc = di.rcItem;
    float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top), s = bcv_.s();
    if (!bcv_.begin(di.hDC, rc)) return;
    bcv_.clear(col(p.card));
    D2D1_RECT_F r = D2D1::RectF(0, 0, w, h);
    bcv_.fill_round(r, 10, col(sel || hover ? p.hover_fill : p.input_bg));
    bcv_.stroke_round(r, 10, col(sel ? p.accent : p.input_border), sel ? 1.6f : 1.f);
    float rx = w - 96 * s;  // right-hand column: tier + source
    unsigned tier_col = t.tier == tools::Tier::Confirm ? p.danger : t.tier == tools::Tier::Moderate ? p.accent : p.ok;
    const wchar_t* tier = t.tier == tools::Tier::Confirm ? L"confirm" : t.tier == tools::Tier::Moderate ? L"moderate" : L"safe";
    bcv_.text(widen(t.name), D2D1::RectF(14 * s, 8 * s, rx - 8 * s, 28 * s), Style::Bold, col(t.available ? p.text : p.sub), Align::Left, true);
    bcv_.text(widen(t.description), D2D1::RectF(14 * s, 29 * s, rx - 8 * s, h - 6 * s), Style::Small, col(p.sub), Align::Left, true);
    bcv_.text(tier, D2D1::RectF(rx, 8 * s, w - 12 * s, 28 * s), Style::Small, col(tier_col), Align::Right, true);
    bcv_.text(t.source == "builtin" ? L"built-in" : t.source == "mcp" ? L"MCP" : L"plugin", D2D1::RectF(rx, 29 * s, w - 12 * s, h - 6 * s), Style::Small, col(t.source == "builtin" ? p.sub : p.accent), Align::Right, true);
    bcv_.end();
}

void Window::tools_action(int id) {
    if (id == ID_SK_NEW) {  // "Open tools folder"
        std::error_code ec;
        std::filesystem::create_directories(plugins::tools_dir(), ec);
        ShellExecuteW(nullptr, L"open", plugins::tools_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == ID_SK_SAVE) {  // "Reload tools": plugin manifests and mcp.json
        if (g_tools_changed) g_tools_changed();
        std::string keep = sel_tool_ >= 0 && sel_tool_ < (int)tools_.size() ? tools_[sel_tool_].name : "";
        load_tools();
        rebuild_rows();
        int pick = 0;
        for (size_t i = 0; i < tools_.size(); ++i) if (tools_[i].name == keep) pick = (int)i;
        select_tool(tools_.empty() ? -1 : pick);
        set_skill_status(widen("Reloaded. " + tools_summary()), mcp_healthy());
        return;
    }
    if (id == ID_SK_DELETE) {
        if (sel_tool_ < 0 || sel_tool_ >= (int)tools_.size() || tools_[sel_tool_].source != "plugin") return;
        std::wstring msg = L"Delete the plugin tool \"" + widen(tools_[sel_tool_].name) + L"\"?\nIts JSON file will be removed.";
        if (MessageBoxW(hwnd_, msg.c_str(), L"VoiceController", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        std::string err;
        if (!plugins::remove_tool(tools_[sel_tool_].name, &err)) { set_skill_status(widen(err), false); return; }
        if (g_tools_changed) g_tools_changed();
        sel_tool_ = 0;
        load_tools();
        rebuild_rows();
        select_tool(tools_.empty() ? -1 : 0);
        set_skill_status(L"Tool deleted.", true);
    }
}

void Window::on_command(int id, int code) {
    if (id == ID_BASEURL || id == ID_APIKEY || id == ID_MODEL || id == ID_SK_NAME || id == ID_SK_DESC || id == ID_SK_INSTR ||
        id == ID_MEM_FACTS || id == ID_MEM_ROUTINES) {
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) inval(frames_[id].r);
        return;
    }
    if (code != BN_CLICKED) return;
    if (id >= ID_CROW0) {
        int idx = conv_scroll_ + (id - ID_CROW0);
        if (idx >= 0 && idx < (int)convs_.size()) select_conv(idx);
        return;
    }
    if (id >= ID_CHIP0 && id < ID_CHIP0 + 3) { on_chip_click(id); return; }
    if (id >= ID_ROW0) { on_row_click(id); return; }
    switch (id) {
    case ID_NAV_SETTINGS: show_page(0); break;
    case ID_NAV_SKILLS: if (sk_mode_ != 0) set_sk_mode(0); show_page(1); break;
    case ID_NAV_TOOLS: if (sk_mode_ != 1) set_sk_mode(1); show_page(1); break;
    case ID_NAV_CONV: show_page(2); break;
    case ID_CV_CLEAR: clear_history(); break;
    case ID_NAV_MEMORY: show_page(3); break;
    case ID_MEM_SAVE: save_memory(); break;
    case ID_TH_SYS: set_theme("system"); break;
    case ID_TH_LIGHT: set_theme("light"); break;
    case ID_TH_DARK: set_theme("dark"); break;
    case ID_PROVIDER: case ID_TIER: case ID_CORNER: case ID_HUDMON: case ID_BACKEND: case ID_UPDATE: pick_dropdown(id); break;
    case ID_PTT: start_capture(false); break;
    case ID_BIND_ADD: start_capture(true); break;
    case ID_BIND_RESET: reset_bindings(); break;
    case ID_DICT_SET: start_capture(false, true); break;
    case ID_DICT_CLEAR:
        dictation_.clear();
        capture_status_.clear();
        update_binding_ui();
        break;
    case ID_TTS: case ID_SUPPRESS: case ID_AUTOSTART: case ID_SCREENSHOTS:
        toggles_[id] = !toggles_[id];
        items_[id].info.selected = toggles_[id];
        InvalidateRect(GetDlgItem(hwnd_, id), nullptr, FALSE);
        if (id == ID_SUPPRESS) inval(bind_warn_rc_);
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
    case ID_SK_NEW: if (sk_mode_) tools_action(id); else begin_new_skill(); break;
    case ID_SK_SAVE: if (sk_mode_) tools_action(id); else save_skill(); break;
    case ID_SK_DELETE: if (sk_mode_) tools_action(id); else delete_skill(); break;
    case ID_SAVE: do_save(); break;
    case IDCANCEL:
        if (capturing_) {
            cancel_capture();  // Esc / Cancel while listening: keep the window open
            break;
        }
        DestroyWindow(hwnd_);
        break;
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
            if (self->page_ == 2 && (int)self->convs_.size() > kConvRows) {
                int dir = GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
                int ns = std::clamp(self->conv_scroll_ + dir, 0, (int)self->convs_.size() - kConvRows);
                if (ns != self->conv_scroll_) { self->conv_scroll_ = ns; self->rebuild_crows(); self->select_conv(self->sel_conv_); }
                return 0;
            }
            if (self->page_ == 1 && self->row_total() > kRowsVisible) {
                int dir = GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
                int ns = std::clamp(self->scroll_ + dir, 0, self->row_total() - kRowsVisible);
                if (ns != self->scroll_) { self->scroll_ = ns; self->rebuild_rows(); }
            }
            return 0;
        case WM_SETTINGCHANGE:
            if (l && lstrcmpW((LPCWSTR)l, L"ImmersiveColorSet") == 0 && ui::mode() == "system") self->refresh_theme();
            return 0;
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            if (self->dl_) self->dl_->cancel = true;
            self->life_->store(false);
            if (self->capturing_) {
                self->capturing_ = false;
                ++self->capture_gen_;
                if (self->hotkeys_) self->hotkeys_->cancel_capture();
            }
            if (self->owned_hotkeys_) {
                self->owned_hotkeys_->stop();
                self->owned_hotkeys_.reset();
            }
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

namespace {
bool is_typing_key(const platform::Binding& b) {
    if (b.kind != platform::Binding::Kind::Key || b.modifiers != 0) return false;
    if (b.key == "space") return true;
    if (b.key.size() != 1) return false;
    char c = b.key[0];
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::string lower_first(std::string s) {
    if (!s.empty()) s[0] = (char)std::tolower((unsigned char)s[0]);
    return s;
}
}  // namespace

std::vector<std::string> binding_warning_lines(const std::vector<platform::Binding>& bindings, bool suppress_default,
                                               const std::vector<platform::Binding>& dictation) {
    std::vector<std::string> out;
    auto add = [&](const std::string& line) {
        if (std::find(out.begin(), out.end(), line) == out.end()) out.push_back(line);
    };
    for (const auto& d : dictation)  // first: the warning area only fits a few lines
        for (const auto& b : bindings)
            if (dictation::bindings_clash(b, d)) add("Dictation clashes with push-to-talk (" + b.describe() + "); choose another");
    std::vector<platform::Binding> all = bindings;
    all.insert(all.end(), dictation.begin(), dictation.end());
    for (size_t i = 0; i < all.size(); ++i) {
        const auto& b = all[i];
        std::string desc = b.describe();
        if (desc.empty()) continue;
        if (b.kind == platform::Binding::Kind::Mouse) {
            std::string w = platform::binding_warning(b);
            if (!w.empty()) add(desc + ": " + lower_first(w));
        } else if (b.kind == platform::Binding::Kind::Key) {
            if (b.modifiers == 0 && b.key == "escape") add(desc + ": Esc cancels capture, choose another key");
            if (suppress_default && is_typing_key(b)) add(desc + ": typing that key will stop working in other apps");
        }
        for (size_t j = 0; i < bindings.size() && j < i; ++j) {
            if (bindings[j] == b) {
                add(desc + " is listed more than once");
                break;
            }
        }
    }
    return out;
}

void SettingsWindow::open(HINSTANCE inst, const Config& current, const HardwareInfo& hw, bool first_run,
                          std::function<void(const Config&)> on_save, platform::HotkeyListener* hotkeys) {
    if (Window::instance) {
        ShowWindow(Window::instance->hwnd(), SW_RESTORE);
        SetForegroundWindow(Window::instance->hwnd());
        return;
    }
    auto* w = new Window(inst, current, hw, first_run, std::move(on_save), hotkeys);
    Window::instance = w;
    if (!w->create()) {
        Window::instance = nullptr;
        delete w;
    }
}

bool SettingsWindow::is_open() { return Window::instance != nullptr; }
HWND SettingsWindow::handle() { return Window::instance ? Window::instance->hwnd() : nullptr; }
void SettingsWindow::set_tools_changed_handler(std::function<void()> fn) { g_tools_changed = std::move(fn); }
void SettingsWindow::notify_history_changed() {
    if (Window::instance) Window::instance->on_history_changed();
}

}  // namespace vc
