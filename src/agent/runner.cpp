#include "agent/runner.h"

#include <ctime>

#include "util.h"

#if defined(_WIN32)
#define VC_OS_NAME "Windows PC"
#define vc_localtime(t, tm) localtime_s(tm, t)
#elif defined(__APPLE__)
#define VC_OS_NAME "Mac"
#define vc_localtime(t, tm) localtime_r(t, tm)
#else
#define VC_OS_NAME "Linux computer"
#define vc_localtime(t, tm) localtime_r(t, tm)
#endif

namespace vc::agent {

std::string build_system_prompt(const RunContext& ctx) {
    char date[64] = {};
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    vc_localtime(&t, &tm);
    std::strftime(date, sizeof(date), "%A, %B %d, %Y %H:%M", &tm);

    std::string p =
        "You are VoiceController, a voice assistant that controls the user's " VC_OS_NAME ". The user's request was spoken "
        "and transcribed, so expect minor transcription errors and interpret them sensibly.\n"
        "- Act by calling the provided tools. Prefer a tool call over explaining how to do something.\n"
        "- Use as few tool calls as possible; chain them only when the request needs it.\n"
        "- When you finish, reply with ONE short plain sentence (under 20 words) that will be spoken aloud: no markdown, "
        "no lists, no emoji.\n"
        "- If a request is ambiguous or impossible, say so briefly instead of guessing risky actions.\n"
        "- Never run destructive or irreversible actions unless the user clearly asked for them.\n"
        "Current date/time: " + std::string(date) + ".\n";
    if (!ctx.skills_text.empty()) p += "\n" + ctx.skills_text;
    if (!ctx.foreground_title.empty() || !ctx.foreground_process.empty()) {
        p += "The user's active window is \"" + ctx.foreground_title + "\" (" + ctx.foreground_process +
             "). Phrases like \"this\", \"this window\" or \"this tab\" refer to it.\n";
    }
    return p;
}

static std::string truncate(const std::string& s, size_t n) {
    return s.size() <= n ? s : s.substr(0, n) + "... [truncated]";
}

static const char* const kNoVision = "(This model cannot see images, so no picture was attached. Use the screen text.)";
static const char* const kNotAllowed =
    "(No picture was attached: sending screenshots to a cloud AI is turned off in Settings. Use the screen text.)";

// Statuses a text-only model or server answers a picture with (not auth, quota or network failures).
static bool rejects_pictures(int status) {
    return status == 400 || status == 404 || status == 413 || status == 415 || status == 422 || status == 500 || status == 501;
}

static bool drop_images(std::vector<Message>& msgs, const std::string& note) {
    bool any = false;
    for (auto& m : msgs) {
        if (m.images.empty()) continue;
        m.images.clear();
        m.content = note + "\n" + m.content;
        any = true;
    }
    return any;
}

RunResult Agent::run(Provider& provider, const std::string& user_text, const RunContext& ctx, const RunHooks& hooks) {
    RunResult result;
    std::vector<Message> msgs;
    msgs.push_back({Message::Role::System, build_system_prompt(ctx)});
    for (auto& e : memory_) {
        msgs.push_back({Message::Role::User, e.user});
        msgs.push_back({Message::Role::Assistant, e.assistant});
    }
    msgs.push_back({Message::Role::User, user_text});

    auto specs = registry_.specs();
    std::string final_text;
    bool finished = false;

    bool pictures_rejected = false;  // the server refused a request that carried a picture
    for (int step = 0; step < max_steps_ + 1 && !finished; ++step) {
        if (hooks.cancel && hooks.cancel->load()) { result.error = "cancelled"; return result; }
        // On the last allowed round, withhold tools so the model must answer.
        const auto offered = step >= max_steps_ ? std::vector<ToolSpec>{} : specs;
        ChatResult r = provider.chat(msgs, offered, hooks.cancel);
        if (!r.ok && rejects_pictures(r.http_status) && drop_images(msgs, kNoVision)) {
            log("the model rejected a picture (HTTP %d); retrying with text only", r.http_status);
            pictures_rejected = true;
            r = provider.chat(msgs, offered, hooks.cancel);
        }
        if (!r.ok) {
            result.error = r.error.empty() ? "the AI request failed" : r.error;
            result.rate_limited = r.rate_limited;
            return result;
        }
        if (r.tool_calls.empty()) {
            final_text = trim(r.text);
            finished = true;
            break;
        }
        Message am;
        am.role = Message::Role::Assistant;
        am.content = r.text;
        am.tool_calls = r.tool_calls;
        msgs.push_back(am);

        for (auto& call : r.tool_calls) {
            Message tm;
            tm.role = Message::Role::Tool;
            tm.tool_call_id = call.id;
            tm.tool_name = call.name;
            const tools::Tool* tool = registry_.find(call.name);
            std::string summary = tools::summarize_call(call.name, call.args);
            if (!tool) {
                tm.content = "Error: unknown tool '" + call.name + "'";
            } else {
                bool allowed = true;
                if (tool->tier == tools::Tier::Confirm && !(tool->auto_approve && tool->auto_approve(call.args))) {
                    std::string what = tool->describe ? tool->describe(call.args) : summary;
                    allowed = hooks.confirm ? hooks.confirm(what) : false;
                }
                if (!allowed) {
                    tm.content = "The user declined this action. Do not retry it.";
                } else {
                    if (hooks.on_tool) hooks.on_tool(call.name, summary);
                    try {
                        const char* why_not = nullptr;
                        if (tool->run_with_images) {
                            if (!ctx.send_images_to_cloud && !provider.images_stay_local()) why_not = kNotAllowed;
                            else if (pictures_rejected || !provider.supports_vision()) why_not = kNoVision;
                        }
                        if (tool->run_with_images && !why_not) {
                            std::vector<Image> images;
                            tm.content = tool->run_with_images(call.args, images);
                            if (!images.empty()) drop_images(msgs, "(older screen capture removed)");  // keep the latest only
                            tm.images = std::move(images);
                        } else {
                            tm.content = tool->run(call.args);
                            if (why_not) tm.content = std::string(why_not) + "\n" + tm.content;  // first, so never cut off
                        }
                    } catch (const std::exception& e) {
                        tm.content = std::string("Error: ") + e.what();
                    }
                }
            }
            // Screen contents go to the model only: not to the log or the conversation history.
            const bool hide = tool && tool->private_result && tm.content.rfind("Error", 0) != 0;
            const std::string shown = hide ? "(screen contents not recorded)" : tm.content;
            log("tool %s -> %s", summary.c_str(), truncate(shown, 200).c_str());
            if (hooks.on_tool_result) hooks.on_tool_result(summary, shown);
            tm.content = truncate(tm.content, 4000);
            msgs.push_back(std::move(tm));
        }
    }

    if (!finished) final_text = "I stopped after " + std::to_string(max_steps_) + " steps.";
    if (final_text.empty()) final_text = "Done.";
    result.ok = true;
    result.answer = final_text;

    memory_.push_back({user_text, final_text});
    while (memory_.size() > 5) memory_.pop_front();
    return result;
}

}  // namespace vc::agent
