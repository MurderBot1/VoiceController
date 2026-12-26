#pragma once
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace vc {

class Tray {
public:
    enum class Icon { Idle, Active, Error, Paused };
    ~Tray();
    bool create(HWND hwnd, UINT callback_msg);
    void set_icon(Icon i);
    void set_tooltip(const std::wstring& t);
    void re_add();  // after Explorer restarts
private:
    HICON make_icon(Icon i);
    NOTIFYICONDATAW nid_{};
    HICON icons_[4] = {};
    bool added_ = false;
};

}  // namespace vc
