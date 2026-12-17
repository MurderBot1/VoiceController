#pragma once
// Windows global push-to-talk: WH_MOUSE_LL + WH_KEYBOARD_LL low-level hooks on a dedicated message-pump thread.
// Implements vc::platform::HotkeyListener (see platform/hotkey.h) and defines make_hotkey_listener().
#include <windows.h>

namespace vc::win_hotkey {

// dwExtraInfo marker carried by every SendInput event from HotkeyListener::replay(). The hooks ignore events with
// this marker so a replayed tap never re-triggers push-to-talk (or updates modifier state).
constexpr ULONG_PTR kReplayMarker = 0x56434B32;  // "VCK2"

inline bool is_replay_marked(ULONG_PTR extra_info) { return extra_info == kReplayMarker; }

}  // namespace vc::win_hotkey
