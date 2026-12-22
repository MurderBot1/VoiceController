#include "tools/invoke.h"

namespace vc::tools {
namespace {
thread_local const CallContext* g_call = nullptr;
}

const CallContext* current_call() { return g_call; }

ScopedCall::ScopedCall(CallContext c) : ctx_(std::move(c)), prev_(g_call) { g_call = &ctx_; }
ScopedCall::~ScopedCall() { g_call = prev_; }

Invocation invoke(const Registry& r, const std::string& name, const json& args, const std::string& prompt_prefix) {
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
        if (c && c->on_tool) c->on_tool(name, summary);
        out.result = tool->run(args);
    } catch (const std::exception& e) {
        out.result = std::string("Error: ") + e.what();
    }
    return out;
}

}  // namespace vc::tools
