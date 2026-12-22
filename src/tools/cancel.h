#pragma once
// Lets a long-running tool notice that the user stopped the conversation that called it (tools only receive their args).
#include <atomic>

namespace vc::tools {

inline thread_local const std::atomic<bool>* t_cancel = nullptr;

struct CancelScope {
    const std::atomic<bool>* prev = t_cancel;
    explicit CancelScope(const std::atomic<bool>* c) { t_cancel = c; }
    ~CancelScope() { t_cancel = prev; }
    CancelScope(const CancelScope&) = delete;
    CancelScope& operator=(const CancelScope&) = delete;
};

inline bool cancel_requested() { return t_cancel && t_cancel->load(); }

}  // namespace vc::tools
