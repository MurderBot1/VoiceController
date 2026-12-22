#pragma once
#include <deque>
#include <functional>
#include <set>
#include <string>

#include "agent/types.h"
#include "tools/registry.h"

namespace vc::agent {

struct RunContext {
    std::string foreground_title;
    std::string foreground_process;
    std::string skills_text;  // enabled skills (see skills::prompt_section)
    bool send_images_to_cloud = false;  // Config::send_screenshots_to_cloud; local models get pictures regardless
    bool select_tools = true;  // Config::select_tools: send only the tool groups the request needs (tools/selector.h)
};

struct RunHooks {
    // Called before a tool runs: `summary` like "set_volume(level=30)".
    std::function<void(const std::string& tool, const std::string& summary)> on_tool;
    // Called after a tool ran (or was declined/unknown) with its result text.
    std::function<void(const std::string& summary, const std::string& result)> on_tool_result;
    // Called for confirm-tier tools. Return true to allow. Must block until the user decides.
    std::function<bool(const std::string& description)> confirm;
    const std::atomic<bool>* cancel = nullptr;
};

struct RunResult {
    bool ok = false;
    std::string answer;  // short text suitable for the HUD and for speech
    std::string error;
    bool rate_limited = false;
};

std::string build_system_prompt(const RunContext& ctx);

// Provider-agnostic multi-step tool-calling loop with a short rolling conversation memory.
class Agent {
public:
    Agent(int max_steps, const tools::Registry& registry) : max_steps_(max_steps), registry_(registry) {}
    RunResult run(Provider& provider, const std::string& user_text, const RunContext& ctx, const RunHooks& hooks);
    void clear_memory() { memory_.clear(); last_groups_.clear(); }
    void set_max_steps(int n) { max_steps_ = n; }

private:
    struct Exchange { std::string user, assistant; };
    std::deque<Exchange> memory_;
    std::set<std::string> last_groups_;  // tool groups of the previous turn
    int max_steps_;
    const tools::Registry& registry_;
};

}  // namespace vc::agent
