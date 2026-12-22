#pragma once
// Windows UI Automation and synthetic input helpers shared by browser.cpp and app_control.cpp.
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <functional>
#include <string>

namespace vc::tools::uia {
using Microsoft::WRL::ComPtr;

// Initialises COM for the current call. The MTA is kept alive for the process so cached elements stay usable.
struct CoScope {
    bool ok;
    CoScope();
    ~CoScope() { if (ok) CoUninitialize(); }
};

ComPtr<IUIAutomation> automation();
std::string take_bstr(BSTR b);
ComPtr<IUIAutomationCondition> type_cond(IUIAutomation* ua, CONTROLTYPEID t);

void key_event(WORD vk, bool down);
void key_combo(WORD mod, WORD key);
// Types Unicode text ('\n' = Enter). `still_ok` is checked before each batch; returns false if it stopped early.
bool send_text(const std::wstring& w, const std::function<bool()>& still_ok = {});

// The role app_snapshot shows for a control type ("element" for anything it does not list).
const char* role_of(CONTROLTYPEID t);
// Elevated (or unreadable, which includes protected system processes) windows are never automated or recorded.
bool is_elevated(DWORD pid);

enum class Button { Left, Right };
void mouse_move(int x, int y);  // screen pixels, across all monitors
void mouse_button(Button b, bool down);  // logical button (respects swapped mouse buttons)
void mouse_click_at(int x, int y, Button b = Button::Left, int count = 1);

}  // namespace vc::tools::uia
