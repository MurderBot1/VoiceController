#include <algorithm>
#include <cstdio>
#include <set>

#include "agent/runner.h"
#include "tools/registry.h"
#include "test.h"
#include "tools/selector.h"

using namespace vc;
using vc::agent::json;

static std::vector<agent::ToolSpec> named(std::initializer_list<const char*> names) {
    std::vector<agent::ToolSpec> out;
    for (auto* n : names) out.push_back({n, "d", tools::schema_object(json::object())});
    return out;
}

static bool offers(const std::vector<agent::ToolSpec>& v, const std::string& name) {
    return std::any_of(v.begin(), v.end(), [&](const agent::ToolSpec& t) { return t.name == name; });
}

TEST(selector_matches_spoken_requests) {
    auto has = [](const char* text, const char* group, const char* proc = "") {
        return tools::match_groups(text, proc).count(group) > 0;
    };
    CHECK(has("Turn the volume down a bit.", "audio"));
    CHECK(has("skip this song", "audio"));
    CHECK(has("set a timer for ten minutes", "timers"));
    CHECK(has("Turn off Wi-Fi", "system"));
    CHECK(has("delete the old zip files in my downloads", "files"));
    CHECK(has("close this tab", "browser"));
    CHECK(has("what's on my screen?", "screen"));
    CHECK(has("click save", "app_ui"));
    CHECK(has("press control s", "input"));
    CHECK(has("click save", "browser", "chrome.exe"));
    CHECK(!has("click save", "browser", "notepad.exe"));
    CHECK(tools::match_groups("hello there").empty());
    CHECK(!has("display the news", "audio"));  // whole words only: "play" is inside "display"
}

TEST(selector_offers_core_matches_and_load_tools) {
    auto all = named({"open_app", "set_volume", "set_timer", "my_plugin"});
    tools::Selector s(all, true);
    s.add_request("turn it up", "");
    auto o = s.offered();
    CHECK(offers(o, "open_app") && offers(o, "set_volume") && offers(o, "my_plugin"));
    CHECK(!offers(o, "set_timer"));
    CHECK(o.back().name == tools::kLoadTools);
    CHECK(o.back().parameters["properties"]["groups"]["items"]["enum"] == json::array({"timers"}));

    CHECK(s.load({{"groups", "nonsense"}}).rfind("Error", 0) == 0);
    CHECK(s.load({{"groups", {"timers"}}}).find("set_timer") != std::string::npos);
    o = s.offered();
    CHECK(offers(o, "set_timer") && !offers(o, tools::kLoadTools) && !s.hiding());

    tools::Selector off(all, false);
    CHECK(off.offered().size() == all.size() && !off.hiding());
}

TEST(selector_routines_and_mcp) {
    tools::Selector s(named({"run_routine", "save_routine"}), true);
    s.add_request("movie night", "", "The user's saved routines. When a request names one, call run_routine.\n- movie night\n");
    CHECK(offers(s.offered(), "run_routine") && !offers(s.offered(), "save_routine"));

    // A few MCP tools are always sent; many are sent per server, by name.
    CHECK(offers(tools::Selector(named({"mcp__github__list_issues"}), true).offered(), "mcp__github__list_issues"));
    auto many = named({"mcp__github__list_issues", "mcp__github__get_pr", "mcp__github__a", "mcp__github__b",
                       "mcp__github__c", "mcp__lights__toggle_lamp", "mcp__lights__a", "mcp__lights__b", "mcp__lights__c"});
    tools::Selector m(many, true);
    CHECK(!offers(m.offered(), "mcp__github__list_issues"));
    m.add_request("any new issues for me", "");
    CHECK(offers(m.offered(), "mcp__github__get_pr") && !offers(m.offered(), "mcp__lights__a"));
    m.add_request("toggle the lamp", "");
    CHECK(offers(m.offered(), "mcp__lights__a"));
}

namespace {
struct Scripted : agent::Provider {
    std::vector<agent::ChatResult> replies;
    std::vector<std::vector<agent::ToolSpec>> seen;
    size_t next = 0;
    std::string id() const override { return "scripted"; }
    agent::ChatResult chat(const std::vector<agent::Message>&, const std::vector<agent::ToolSpec>& t,
                           const std::atomic<bool>*) override {
        seen.push_back(t);
        return next < replies.size() ? replies[next++] : agent::ChatResult{true, "Done."};
    }
    agent::TestResult test() override { return {}; }
};
agent::ChatResult calls(const char* name, json args) {
    agent::ChatResult r;
    r.ok = true;
    r.tool_calls = {{"c", name, std::move(args), json()}};
    return r;
}
}  // namespace

TEST(selector_in_agent_loop_loads_runs_and_keeps_the_group_for_follow_ups) {
    tools::Registry reg;
    int ran = 0;
    reg.add({"open_app", "d", tools::schema_object(json::object()), tools::Tier::Safe, [](const json&) { return std::string("ok"); }, nullptr});
    reg.add({"set_timer", "d", tools::schema_object(json::object()), tools::Tier::Safe, [&](const json&) { ++ran; return std::string("ok"); }, nullptr});
    agent::Agent ag(1, reg);  // a single tool step: load_tools must not use it up
    Scripted p;
    p.replies = {calls("load_tools", {{"groups", {"timers"}}}), calls("set_timer", json::object())};
    CHECK(ag.run(p, "nudge me later", {}, {}).ok);
    CHECK(ran == 1);
    CHECK(p.seen.size() == 3);
    CHECK(!offers(p.seen[0], "set_timer") && offers(p.seen[0], "load_tools"));
    CHECK(offers(p.seen[1], "set_timer"));

    CHECK(ag.run(p, "and another", {}, {}).ok);
    CHECK(offers(p.seen.back(), "set_timer"));

    // Calling the group by name works like load_tools.
    agent::Agent other(1, reg);
    Scripted q;
    q.replies = {calls("timers", json::object()), calls("set_timer", json::object())};
    CHECK(other.run(q, "nudge me later", {}, {}).ok);
    CHECK(ran == 2 && offers(q.seen[1], "set_timer"));
}

// A tool missing from the selector's table is sent with every request, which undoes the point of selecting.
TEST(selector_every_builtin_tool_is_grouped_or_core) {
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    const std::set<std::string> core = {"open_app", "open_url", "web_search", "window_action"};
    for (auto& t : reg.list())
        if (tools::group_of(t.name).empty() && !core.count(t.name)) {
            std::printf("ungrouped tool: %s\n", t.name.c_str());
            CHECK(false);
        }
}
