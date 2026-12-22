#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace vc {

enum class HudKind { Hidden, Listening, Transcribing, Thinking, Running, Done, Error, Info, Dictating };

// Bottom-corner always-on-top HUD showing a stack of cards: one per conversation with an agent, plus short-lived
// toasts and the live "Listening" card. Per-pixel-alpha layered window (Direct2D/DirectWrite) that never activates,
// so the user's foreground window keeps keyboard focus. Cards are clickable (select / dismiss); empty space between
// them is fully transparent and therefore click-through.
// All methods must be called on the UI thread.
class Overlay {
public:
    static constexpr int kToastId = -1;   // transient system notices (replaced in place, auto-hide)
    static constexpr int kListenId = -2;  // the live "Listening..." card
    static constexpr unsigned long long kHourMs = 60ull * 60 * 1000;

    ~Overlay();
    bool create(HINSTANCE inst);
    // monitor: "primary" (default) or "active" (the monitor of the foreground window)
    void configure(const std::string& corner, double opacity, const std::string& monitor = "primary");
    void set_level_source(std::function<float()> f) { level_src_ = std::move(f); }

    // Conversation cards. Creating a card puts it at the bottom of the conversation stack; updating keeps its place.
    // ttl_ms: time of inactivity after which the card dismisses itself (0 = never).
    void show_card(int id, HudKind kind, const std::wstring& status, const std::wstring& transcript = L"",
                   const std::wstring& detail = L"", unsigned long long ttl_ms = kHourMs, int message_count = 1);
    void remove_card(int id);
    bool has_card(int id) const;

    // Toast / listening helpers (legacy single-message API).
    void show(HudKind kind, const std::wstring& status, const std::wstring& transcript = L"", const std::wstring& detail = L"",
              double autohide_seconds = 0);
    void hide();  // removes the toast

    void set_selected(int id);  // 0 = none
    int selected() const { return selected_; }

    // Called when the user clicks a card's dismiss button, when a card expires, or when a conversation card is clicked.
    void set_handlers(std::function<void(int)> on_dismiss, std::function<void(int)> on_select) {
        on_dismiss_ = std::move(on_dismiss);
        on_select_ = std::move(on_select);
    }

private:
    struct Card {
        int id;
        HudKind kind;
        std::wstring status, transcript, detail;
        unsigned long long expires = 0;  // GetTickCount64 deadline, 0 = never
        int messages = 1;
        ULONGLONG shown_at = 0;
    };
    struct Hit { int id; RECT card; RECT close; };

    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    void on_timer();
    void render();
    void update_timer();
    bool ensure_surface(int w, int h);
    bool make_target();     // (re)creates the Direct2D render target + brush
    void recover_target();  // a draw failed (target lost): rebuild it and redraw once
    bool recovering_ = false;
    Card* find(int id);
    void upsert(Card c);
    void handle_click(POINT pt);
    void handle_move(POINT pt);
    bool animated() const;

    HWND hwnd_ = nullptr;
    std::vector<Card> cards_;
    std::string corner_ = "bottom_right";
    std::string monitor_ = "primary";
    double opacity_ = 0.92;
    float bars_[24] = {};
    std::function<float()> level_src_;
    std::function<void(int)> on_dismiss_, on_select_;
    int selected_ = 0;

    std::vector<Hit> hits_;
    int hover_close_ = 0, hover_card_ = 0;
    bool tracking_ = false;
    UINT_PTR timer_interval_ = 0;

    // GDI surface + D2D
    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr, old_bmp_ = nullptr;
    int surf_w_ = 0, surf_h_ = 0;
    struct D2D;
    D2D* d2d_ = nullptr;
};

}  // namespace vc
