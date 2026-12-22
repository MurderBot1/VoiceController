#pragma once
// The UI-facing side of the assistant, implemented once per front end: the Win32/Direct2D app (Windows) and the Qt 6 app
// (macOS, Linux). core::Assistant (assistant.h) owns all behaviour and only talks to the user through this interface.
#include <functional>
#include <string>

namespace vc::core {

enum class CardKind { Listening, Transcribing, Thinking, Running, Done, Error, Info, Dictating };

// One conversation card in the HUD stack.
struct Card {
    int id = 0;                 // > 0
    CardKind kind = CardKind::Info;
    std::string status;         // "Done", "Thinking...", ...
    std::string transcript;     // what the user said (quoted by the front end)
    std::string detail;         // answer / error / current tool call
    int messages = 1;           // completed exchanges in this conversation
    bool sticky = false;        // stays until dismissed (timer alerts): no idle expiry
};

class Frontend {
public:
    virtual ~Frontend() = default;

    // All methods run on the UI thread unless stated otherwise.
    virtual void show_card(const Card& card) = 0;        // create or update; a card persists until remove_card (1 h idle expiry is the front end's job: call Assistant::dismiss)
    virtual void remove_card(int id) = 0;
    virtual void show_listening(const std::string& reply_hint) = 0;  // live "Listening..." card with a mic meter; empty hint = new message
    // Live card while the dictation binding is held (hide_listening() removes it). Default: the listening card.
    virtual void show_dictating() { show_listening("Dictation - your words are typed, not run"); }
    virtual void hide_listening() = 0;
    virtual void toast(CardKind kind, const std::string& title, const std::string& detail, double seconds) = 0;  // transient notice
    virtual int selected_card() const = 0;               // card the user clicked to reply to (0 = none)
    virtual void clear_selection() = 0;
    virtual void speech_status(bool ready, const std::string& backend_text) = 0;  // tray tooltip/menu text; ready=false while loading
    virtual void open_settings(bool first_run) = 0;
    virtual void set_recording(bool recording) = 0;      // tray icon state

    // WORKER THREAD, blocking: ask the user to approve an action ("Run PowerShell: ..."); false on deny or after 30 s.
    virtual bool confirm(const std::string& description) = 0;

    // Thread-safe: run `fn` on the UI thread.
    virtual void post(std::function<void()> fn) = 0;
};

}  // namespace vc::core
