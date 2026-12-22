#include "tools/invoke.h"

#include "tools/cancel.h"

namespace vc::tools {
namespace {
thread_local const CallContext* g_call = nullptr;
}

const CallContext* current_call() { return g_call; }

ScopedCall::ScopedCall(CallContext c) : ctx_(std::move(c)), prev_(g_call) { g_call = &ctx_; }
ScopedCall::~ScopedCall() { g_call = prev_; }

Invocation invoke(const Registry& r, const std::string& name, const json& args, const std::string& prompt_prefix,
                  bool want_pictures) {
    Invocation out;
    const Tool* tool = r.find(name);
    if (!tool) {
        out.result = "Error: unknown tool '" + name + "'";
        return out;
    }
    const CallContext* c = g_call;
    std::string summary = summarize_call(name, args);
    try {
        if (tool->tier == Tier::Confirm && !(tool->auto_approve && tool->auto_approve(args))) {
            std::string what = tool->describe ? tool->describe(args) : summary;
            if (!c || !c->confirm || !c->confirm(prompt_prefix + what)) {
                out.declined = true;
                out.result = "The user declined this action. Do not retry it.";
                return out;
            }
        }
        if (c && c->cancel && c->cancel->load()) {  // stopped, possibly while we were asking
            out.declined = true;
            out.result = "Cancelled by the user.";
            return out;
        }
        if (c && c->on_tool) c->on_tool(name, summary);
        CancelScope cancel_scope(c ? c->cancel : nullptr);
        const char* why_not = want_pictures && tool->run_with_images && c ? c->no_pictures : nullptr;
        if (want_pictures && tool->run_with_images && !why_not) {
            out.result = tool->run_with_images(args, out.images);
        } else {
            out.result = tool->run(args);
            if (why_not) out.result = std::string(why_not) + "\n" + out.result;  // first, so never cut off
        }
        if (c && tool->private_result && out.result.rfind("Error", 0) != 0) c->private_seen = true;
    } catch (const std::exception& e) {
        out.result = std::string("Error: ") + e.what();
    }
    return out;
}

}  // namespace vc::tools
