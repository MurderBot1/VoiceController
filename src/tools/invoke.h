#pragma once
// The one place a tool call is gated by its safety tier. Used by the agent loop and by routines, so a routine step can
// never skip a confirmation the same call would need on its own.
#include <atomic>
#include <functional>
#include <string>

#include "tools/registry.h"

namespace vc::tools {

// What the current conversation offers to a running tool (per thread; set by the agent loop).
struct CallContext {
    std::string request;  // the user's own words for this turn
    std::function<bool(const std::string& description)> confirm;  // empty = nobody to ask, so confirm calls are declined
    std::function<void(const std::string& tool, const std::string& summary)> on_tool;
    const std::atomic<bool>* cancel = nullptr;
};

const CallContext* current_call();  // null outside an agent run

class ScopedCall {
public:
    explicit ScopedCall(CallContext c);
    ~ScopedCall();
    ScopedCall(const ScopedCall&) = delete;
    ScopedCall& operator=(const ScopedCall&) = delete;
private:
    CallContext ctx_;
    const CallContext* prev_;
};

struct Invocation {
    std::string result;
    bool declined = false;
};

// Looks the tool up, asks for confirmation when its tier needs it, then runs it. `prompt_prefix` is put in front of the
// confirmation text (routines use it to say which step is asking).
Invocation invoke(const Registry& r, const std::string& name, const json& args, const std::string& prompt_prefix = "");

}  // namespace vc::tools
