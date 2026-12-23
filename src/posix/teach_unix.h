#pragma once
// Teach by doing on macOS/Linux: the recorder. The indicator and review window are supplied by the front end (Qt), so
// a build without a window system simply reports that watching is not available.
#include <functional>
#include <string>

namespace vc::teach::unix_rec {

struct SaveResult {
    bool saved = false, exists = false;  // exists: ask whether to replace, then call again with replace = true
    std::string error;
};

struct Ui {
    // All are called from a worker thread and must not block. `finish` may be called from the UI thread.
    std::function<void(int seconds, std::function<void(bool discard)> finish)> show_indicator;
    std::function<void()> hide_indicator;
    // Nothing is saved unless the user presses Save. `closed` is called once when the window goes away.
    std::function<void(std::string text, std::string suggested_name, bool can_save,
                       std::function<SaveResult(const std::string& name, bool replace)> save, std::function<void()> closed)>
        review;
    std::function<void()> close_review;
};

void set_ui(Ui ui);
void shutdown();  // discards anything in progress and waits for the recorder thread

// Turns a recorded shortcut into what teach::Session understands: Cmd+V etc. in a text field are Ctrl+V etc.
std::string session_keys(const std::string& keys, const std::string& focused_role, bool mac);

}  // namespace vc::teach::unix_rec
