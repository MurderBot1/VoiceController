#pragma once
// The screen capture operations as core::Assistant sees them. Windows provides them (tools/capture_tools.cpp); on other
// systems the members stay empty and capture requests go to the AI like any other.
#include <atomic>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>

namespace vc::tools::capture {

struct Outcome {
    bool ok = false;
    int id = 0;          // recordings: which one, to stop exactly that one
    std::string title;   // HUD card status, e.g. "Recording"
    std::string message;  // where the file is, or what went wrong
};

// Told about recordings that ended without being asked to by the caller (Stop button, time limit, error).
using Notify = std::function<void(const Outcome&)>;

struct Host {
    std::function<Outcome(const nlohmann::json& args, const std::atomic<bool>* cancel)> screenshot, record;
    std::function<Outcome(int id)> stop;  // 0 = whatever is recording
    std::function<bool()> recording;
    std::function<Outcome(const std::string& kind)> open_last;  // "screenshot" | "recording" | "any"
    std::function<void(Notify)> set_notify;
    std::function<void()> shutdown;  // finish the file of a running recording
};

}  // namespace vc::tools::capture
