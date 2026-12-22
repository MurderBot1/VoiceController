#pragma once
// Puts the app_click / app_type rules (app_logic.h) on the blind keyboard tools: type_text and press_hotkey act on
// whatever is in front, so each call looks at it first. Platform code supplies the two window functions.
#include <functional>
#include <string>
#include <utility>

#include "tools/app_logic.h"
#include "tools/invoke.h"
#include "tools/registry.h"

namespace vc::tools {

struct InputProbe {
    std::function<app::InputContext()> look;                   // what is in front and focused now
    std::function<void(const app::InputContext&)> restore;     // bring that window back after our own prompt (may be empty)
};

// `arg` is the string argument ("text" or "keys"); `is_text` selects the rules.
inline Tool guard_input(Tool t, const char* arg, bool is_text, InputProbe probe) {
    struct Checked {
        bool prompted = false;
        app::InputContext ctx;
    };
    static thread_local Checked checked;  // what the user is being asked about, per conversation thread

    auto value = [arg](const json& a) {
        return a.is_object() && a.contains(arg) && a[arg].is_string() ? a[arg].get<std::string>() : std::string();
    };
    auto judge = [is_text](const app::InputContext& c, const std::string& v) {
        return is_text ? app::judge_text(c, v) : app::judge_hotkey(c, v);
    };

    t.tier = Tier::Confirm;
    t.auto_approve = [probe, value, judge](const json& a) {
        checked = {};
        if (value(a).empty()) return true;  // the call itself reports the error
        app::InputContext c = probe.look();
        if (judge(c, value(a)) != app::InputVerdict::Confirm) return true;
        checked.ctx = std::move(c);
        return false;
    };
    t.describe = [value, is_text](const json& a) {
        checked.prompted = true;
        std::string v = value(a);
        if (v.size() > 300) v = v.substr(0, 300) + "...";
        std::string where = checked.ctx.title.empty() ? std::string() : " in \"" + checked.ctx.title.substr(0, 60) + "\"";
        if (!checked.ctx.process.empty()) where += " (" + checked.ctx.process + ")";
        return (is_text ? "Type \"" + v + "\"" : "Press " + v) + (where.empty() ? " in the active window" : where);
    };
    t.run = [probe, value, judge, inner = std::move(t.run)](const json& a) -> std::string {
        Checked before = std::exchange(checked, {});
        std::string v = value(a);
        if (v.empty()) return inner(a);
        // No call context = not the model (dictation types the user's own words): only password fields are refused.
        const bool from_model = current_call() != nullptr;
        app::InputContext c = probe.look();
        if (from_model && before.prompted) {
            if (c.window != before.ctx.window && probe.restore) {
                probe.restore(before.ctx);
                c = probe.look();
            }
            if (c.window != before.ctx.window || c.role != before.ctx.role || c.name != before.ctx.name)
                return "Error: the focus changed while waiting for approval; nothing was typed or pressed.";
        }
        if (!from_model) c.own_window = false;
        app::InputVerdict verdict = judge(c, v);
        if (verdict == app::InputVerdict::Refuse) {
            if (c.own_window) return "Error: refusing to send keys to VoiceController's own windows.";
            return "Error: refusing to type into a password field. Ask the user to type it themselves.";
        }
        if (from_model && verdict == app::InputVerdict::Confirm && !before.prompted)
            return "Error: the focus changed, so this now needs the user's approval. Call the tool again.";
        return inner(a);
    };
    return t;
}

}  // namespace vc::tools
