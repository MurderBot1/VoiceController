#pragma once
#include <windows.h>

#include <functional>
#include <string>

namespace vc {

enum class HudKind { Hidden, Listening, Transcribing, Thinking, Running, Done, Error, Info };

// Bottom-corner always-on-top HUD. Per-pixel-alpha layered window drawn with Direct2D/DirectWrite.
// Never activates (WS_EX_NOACTIVATE) so the user's foreground window keeps keyboard focus.
// All methods must be called on the UI thread.
class Overlay {
public:
    ~Overlay();
    bool create(HINSTANCE inst);
    // monitor: "primary" (default) or "active" (the monitor of the foreground window)
    void configure(const std::string& corner, double opacity, const std::string& monitor = "primary");
    void set_level_source(std::function<float()> f) { level_src_ = std::move(f); }
    // autohide_seconds <= 0 keeps the HUD up until the next update or hide().
    void show(HudKind kind, const std::wstring& status, const std::wstring& transcript = L"",
              const std::wstring& detail = L"", double autohide_seconds = 0);
    void hide();
    HudKind kind() const { return kind_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    void on_timer(UINT_PTR id);
    void render();
    bool ensure_surface(int w, int h);

    HWND hwnd_ = nullptr;
    HudKind kind_ = HudKind::Hidden;
    std::wstring status_, transcript_, detail_;
    std::string corner_ = "bottom_right";
    std::string monitor_ = "primary";
    double opacity_ = 0.92;
    ULONGLONG shown_at_ = 0, hide_at_ = 0;
    float level_ = 0.f;
    float bars_[24] = {};
    std::function<float()> level_src_;

    // GDI surface + D2D
    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr, old_bmp_ = nullptr;
    int surf_w_ = 0, surf_h_ = 0;
    struct D2D;
    D2D* d2d_ = nullptr;
};

}  // namespace vc
