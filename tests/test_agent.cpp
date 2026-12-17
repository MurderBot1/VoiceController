#include "agent/runner.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "test.h"
#include "tools/registry.h"

using namespace vc;
using vc::agent::json;

// ---- request building / response parsing for each wire format -------------------------------------

static std::vector<agent::ToolSpec> sample_tools() {
    return {{"set_volume", "Set volume", tools::schema_object({{"level", tools::prop_int("0-100")}}, {"level"})}};
}

static std::vector<agent::Message> sample_conversation() {
    using R = agent::Message::Role;
    agent::Message call;
    call.role = R::Assistant;
    call.tool_calls = {{"call_1", "set_volume", {{"level", 30}}, json()}, {"call_2", "get_volume", json::object(), json()}};
    agent::Message r1; r1.role = R::Tool; r1.tool_call_id = "call_1"; r1.tool_name = "set_volume"; r1.content = "ok";
    agent::Message r2; r2.role = R::Tool; r2.tool_call_id = "call_2"; r2.tool_name = "get_volume"; r2.content = "30";
    return {{R::System, "sys"}, {R::User, "turn it down"}, call, r1, r2};
}

TEST(ollama_format) {
    auto j = agent::ollama::build_request("m", sample_conversation(), sample_tools());
    CHECK(j["model"] == "m" && j["stream"] == false);
    CHECK(j["messages"].size() == 5);
    CHECK(j["messages"][2]["tool_calls"][0]["function"]["arguments"]["level"] == 30);  // arguments are an object
    CHECK(j["messages"][3]["role"] == "tool");
    CHECK(j["tools"][0]["function"]["name"] == "set_volume");

    auto r = agent::ollama::parse_response(json::parse(R"({"message":{"role":"assistant","content":"",
        "tool_calls":[{"function":{"name":"set_volume","arguments":{"level":50}}}]}})"));
    CHECK(r.ok && r.tool_calls.size() == 1 && r.tool_calls[0].args["level"] == 50);
}

TEST(openai_format) {
    auto j = agent::openai::build_request("gpt", sample_conversation(), sample_tools());
    CHECK(j["messages"][2]["content"].is_null());
    CHECK(j["messages"][2]["tool_calls"][0]["function"]["arguments"].is_string());  // arguments are a JSON string
    CHECK(j["messages"][3]["tool_call_id"] == "call_1");
    CHECK(j["tool_choice"] == "auto");

    auto r = agent::openai::parse_response(json::parse(R"({"choices":[{"message":{"content":null,
        "tool_calls":[{"id":"abc","type":"function","function":{"name":"set_volume","arguments":"{\"level\":10}"}}]}}]})"));
    CHECK(r.ok && r.tool_calls[0].id == "abc" && r.tool_calls[0].args["level"] == 10);
    auto bad = agent::openai::parse_response(json::parse(R"({"choices":[]})"));
    CHECK(!bad.ok);
}

TEST(anthropic_format) {
    auto j = agent::anthropic::build_request("claude", sample_conversation(), sample_tools());
    CHECK(j["system"] == "sys");
    CHECK(j["tools"][0]["input_schema"]["type"] == "object");
    // user, assistant(tool_use x2), user(tool_result x2 merged)
    CHECK(j["messages"].size() == 3);
    CHECK(j["messages"][1]["content"][0]["type"] == "tool_use");
    CHECK(j["messages"][2]["content"].size() == 2 && j["messages"][2]["content"][0]["type"] == "tool_result");

    auto r = agent::anthropic::parse_response(json::parse(R"({"content":[{"type":"text","text":"hi"},
        {"type":"tool_use","id":"tu1","name":"set_volume","input":{"level":5}}]})"));
    CHECK(r.ok && r.text == "hi" && r.tool_calls[0].id == "tu1" && r.tool_calls[0].args["level"] == 5);
}

TEST(gemini_format) {
    auto tools = sample_tools();
    tools[0].parameters["additionalProperties"] = false;  // must be stripped
    auto conv = sample_conversation();
    conv[2].tool_calls[0].extra = {{"thoughtSignature", "sig"}};
    auto j = agent::gemini::build_request(conv, tools);
    CHECK(j["systemInstruction"]["parts"][0]["text"] == "sys");
    CHECK(!j["tools"][0]["functionDeclarations"][0]["parameters"].contains("additionalProperties"));
    CHECK(j["contents"].size() == 3);  // user, model(functionCalls), user(functionResponses merged)
    CHECK(j["contents"][1]["role"] == "model" && j["contents"][1]["parts"][0]["thoughtSignature"] == "sig");
    CHECK(j["contents"][2]["parts"].size() == 2 && j["contents"][2]["parts"][0].contains("functionResponse"));

    auto r = agent::gemini::parse_response(json::parse(R"({"candidates":[{"content":{"parts":[
        {"functionCall":{"name":"set_volume","args":{"level":7}},"thoughtSignature":"s"}]}}]})"));
    CHECK(r.ok && r.tool_calls[0].args["level"] == 7 && r.tool_calls[0].extra["thoughtSignature"] == "s");
}

TEST(error_message_parsing) {
    CHECK(agent::error_message_from_body(R"({"error":{"message":"bad key"}})", 401) == "HTTP 401: bad key");
    CHECK(agent::error_message_from_body(R"({"error":"nope"})", 404) == "HTTP 404: nope");
}

// ---- agent loop with a scripted provider -----------------------------------------------------------

namespace {
class ScriptedProvider : public agent::Provider {
public:
    std::vector<agent::ChatResult> script;
    size_t i = 0;
    std::vector<size_t> tool_counts;  // number of tools offered per call
    std::string id() const override { return "mock"; }
    agent::ChatResult chat(const std::vector<agent::Message>&, const std::vector<agent::ToolSpec>& t, const std::atomic<bool>*) override {
        tool_counts.push_back(t.size());
        return i < script.size() ? script[i++] : agent::ChatResult{true, "fallback", {}, "", 200, false};
    }
    agent::TestResult test() override { return {true, "ok", {}}; }
};

agent::ChatResult tool_turn(const std::string& name, json args) {
    agent::ChatResult r;
    r.ok = true;
    r.tool_calls = {{"id1", name, std::move(args), json()}};
    return r;
}
agent::ChatResult text_turn(const std::string& t) { agent::ChatResult r; r.ok = true; r.text = t; return r; }
}  // namespace

TEST(agent_runs_tool_then_answers) {
    tools::Registry reg;
    int last_level = -1;
    reg.add({"set_volume", "x", tools::schema_object({{"level", tools::prop_int("")}}), tools::Tier::Safe,
             [&](const json& a) { last_level = a.value("level", -1); return std::string("volume set"); }, nullptr});
    ScriptedProvider p;
    p.script = {tool_turn("set_volume", {{"level", 30}}), text_turn("Volume set to 30.")};
    agent::Agent agent(5, reg);
    std::string seen;
    agent::RunHooks hooks;
    hooks.on_tool = [&](const std::string&, const std::string& s) { seen = s; };
    auto r = agent.run(p, "volume to 30", {}, hooks);
    CHECK(r.ok && r.answer == "Volume set to 30.");
    CHECK(last_level == 30);
    CHECK(seen == "set_volume(level=30)");
}

TEST(agent_confirm_tier_can_be_declined) {
    tools::Registry reg;
    bool ran = false;
    reg.add({"lock", "x", tools::schema_object(json::object()), tools::Tier::Confirm,
             [&](const json&) { ran = true; return std::string("locked"); }, nullptr});
    ScriptedProvider p;
    p.script = {tool_turn("lock", json::object()), text_turn("Okay, not locking.")};
    agent::Agent agent(5, reg);
    agent::RunHooks hooks;
    hooks.confirm = [](const std::string&) { return false; };
    auto r = agent.run(p, "lock", {}, hooks);
    CHECK(r.ok && !ran);

    p.i = 0;
    hooks.confirm = [](const std::string&) { return true; };
    r = agent.run(p, "lock", {}, hooks);
    CHECK(r.ok && ran);
}

TEST(agent_step_cap_withholds_tools) {
    tools::Registry reg;
    reg.add({"noop", "x", tools::schema_object(json::object()), tools::Tier::Safe, [](const json&) { return std::string("ok"); }, nullptr});
    ScriptedProvider p;
    for (int i = 0; i < 10; ++i) p.script.push_back(tool_turn("noop", json::object()));
    agent::Agent agent(3, reg);
    auto r = agent.run(p, "loop forever", {}, {});
    CHECK(r.ok && r.answer.find("stopped after 3 steps") != std::string::npos);
    CHECK(p.tool_counts.size() == 4 && p.tool_counts[2] == 1 && p.tool_counts[3] == 0);  // last round offers no tools
}

TEST(agent_reports_errors_and_rate_limits) {
    tools::Registry reg;
    ScriptedProvider p;
    agent::ChatResult limited;
    limited.error = "HTTP 429: slow down";
    limited.rate_limited = true;
    p.script = {limited};
    agent::Agent agent(5, reg);
    auto r = agent.run(p, "hi", {}, {});
    CHECK(!r.ok && r.rate_limited && r.error.find("429") != std::string::npos);
}

TEST(agent_memory_is_bounded) {
    tools::Registry reg;
    ScriptedProvider p;
    for (int i = 0; i < 12; ++i) p.script.push_back(text_turn("ok"));
    agent::Agent agent(5, reg);
    for (int i = 0; i < 12; ++i) CHECK(agent.run(p, "q" + std::to_string(i), {}, {}).ok);
}

TEST(unknown_tool_is_reported_to_model) {
    tools::Registry reg;
    ScriptedProvider p;
    p.script = {tool_turn("does_not_exist", json::object()), text_turn("Sorry.")};
    agent::Agent agent(5, reg);
    CHECK(agent.run(p, "x", {}, {}).ok);
}

TEST(system_prompt_mentions_active_window) {
    auto s = agent::build_system_prompt({"Untitled - Notepad", "notepad.exe"});
    CHECK(s.find("Untitled - Notepad") != std::string::npos && s.find("notepad.exe") != std::string::npos);
}

TEST(secrets_roundtrip) {
    const std::string id = "unit-test-provider";
    CHECK(secrets::set_key(id, "sk-test-123"));
    CHECK(secrets::get_key(id) == "sk-test-123");
    CHECK(secrets::has_key(id));
    secrets::remove_key(id);
    CHECK(!secrets::has_key(id));
}
