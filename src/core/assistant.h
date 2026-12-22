#pragma once
// core::Assistant: everything behind the UI, shared by all front ends. It owns the speech engine, recorder, player, tool
// registry, conversation sessions (one agent each), history, TTS queue and update checks, and drives a Frontend.
// Extracted from the Win32 App class (src/app/app.cpp); behaviour must stay identical (see IMPL.MD "Multi-conversation HUD").
#include <memory>
#include <string>

#include "app/config.h"
#include "core/frontend.h"
#include "platform/hotkey.h"

namespace vc::tools { class Registry; }

namespace vc::core {

class Assistant {
public:
    // `cfg` outlives the assistant; the front end edits it (Settings) and calls apply_config().
    Assistant(Frontend& ui, Config& cfg);
    ~Assistant();

    // ---- lifecycle (UI thread)
    void start();       // hardware detect, provision missing components, load the speech engine in the background
    void shutdown();    // cancel conversations, join workers
    void apply_config();// settings changed: re-read theme/provider/tts/bindings and push them to the hotkey listener

    // ---- input (any thread)
    void ptt_event(bool down, const platform::Binding& which);   // from HotkeyListener

    // ---- user actions from the UI (UI thread)
    void dismiss(int card_id);      // x clicked or 1 h idle expiry: cancels the agent, stops its voice, removes the card
    void select(int card_id);       // card clicked: toggles reply selection (Frontend::selected_card must reflect it)
    void submit_text(const std::string& text);   // typed command (dev/automation); replies to the selected card like the mic does

    // ---- queries
    float mic_level() const;                    // 0..1 for the listening meter
    bool idle() const;                          // no conversation working, not recording (safe moment for self-update)
    bool speech_ready() const;
    std::string backend_text() const;           // "Parakeet STT on CPU"
    tools::Registry& registry();
    void reload_mcp();  // re-reads mcp.json; returns at once

    // Hotkey listener owned by the assistant so every front end gets identical push-to-talk behaviour. Front ends use it for
    // the "press the key you want" capture in Settings.
    platform::HotkeyListener& hotkeys();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vc::core
