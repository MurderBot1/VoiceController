// Pictures in messages: wire formats, the privacy/vision rules of the agent loop, and keeping them out of records.
#include "agent/runner.h"
#include "agent/types.h"
#include "test.h"
#include "tools/registry.h"

using namespace vc;
using vc::agent::json;

static std::vector<agent::Message> picture_conversation() {
    using R = agent::Message::Role;
    agent::Message call;
    call.role = R::Assistant;
    call.tool_calls = {{"c1", "look", json::object(), json()}, {"c2", "other", json::object(), json()}};
    agent::Message r1; r1.role = R::Tool; r1.tool_call_id = "c1"; r1.tool_name = "look"; r1.content = "seen";
    r1.images = {{"image/png", "QUJD"}};
    agent::Message r2; r2.role = R::Tool; r2.tool_call_id = "c2"; r2.tool_name = "other"; r2.content = "ok";
    return {{R::System, "sys"}, {R::User, "look"}, call, r1, r2};
}

TEST(images_ollama_and_openai_follow_all_tool_results) {
    auto o = agent::ollama::build_request("m", picture_conversation(), {});
    CHECK(o["messages"].size() == 6);
    CHECK(o["messages"][3]["role"] == "tool" && o["messages"][4]["role"] == "tool");
    CHECK(o["messages"][5]["role"] == "user" && o["messages"][5]["images"][0] == "QUJD");

    auto a = agent::openai::build_request("m", picture_conversation(), {});
    CHECK(a["messages"].size() == 6);
    CHECK(a["messages"][3]["content"] == "seen");  // tool content stays a string
    CHECK(a["messages"][5]["content"][1]["image_url"]["url"] == "data:image/png;base64,QUJD");
}

TEST(images_anthropic_inside_tool_result) {
    auto j = agent::anthropic::build_request("m", picture_conversation(), {});
    auto& blocks = j["messages"][2]["content"];
    CHECK(blocks.size() == 2);
    CHECK(blocks[0]["content"][0]["type"] == "image" && blocks[0]["content"][0]["source"]["media_type"] == "image/png");
    CHECK(blocks[0]["content"][1]["text"] == "seen");
    CHECK(blocks[1]["content"] == "ok");
}

TEST(images_gemini_layout_depends_on_model) {
    auto old = agent::gemini::build_request(picture_conversation(), {}, "gemini-2.5-flash");
    CHECK(old["contents"].size() == 3);
    auto& parts = old["contents"][2]["parts"];
    CHECK(parts.size() == 4 && parts[0].contains("functionResponse") && parts[1].contains("functionResponse"));
    CHECK(parts[3]["inlineData"]["data"] == "QUJD");

    auto conv = picture_conversation();
    conv[2].tool_calls[0].extra = {{"id", "g-1"}};
    auto neu = agent::gemini::build_request(conv, {}, "gemini-3-flash");
    auto& fr = neu["contents"][2]["parts"][0]["functionResponse"];
    CHECK(neu["contents"][2]["parts"].size() == 2);
    CHECK(fr["id"] == "g-1" && neu["contents"][1]["parts"][0]["functionCall"]["id"] == "g-1");
    CHECK(fr["parts"][0]["inlineData"]["data"] == "QUJD");
    CHECK(fr["response"]["image1"]["$ref"] == fr["parts"][0]["inlineData"]["displayName"]);
}

TEST(images_local_endpoint_detection) {
    CHECK(agent::is_loopback_url("http://localhost:11434"));
    CHECK(agent::is_loopback_url("http://127.0.0.1:1234/v1"));
    CHECK(agent::is_loopback_url("http://[::1]:8080"));
    CHECK(!agent::is_loopback_url("http://192.168.1.5:11434"));
    CHECK(!agent::is_loopback_url("http://localhost.example.com"));
    CHECK(!agent::is_loopback_url("http://127.example.com"));
    CHECK(!agent::is_loopback_url("http://localhost@evil.example"));
    CHECK(agent::is_ollama_cloud_model("gpt-oss:120b-cloud") && agent::is_ollama_cloud_model("glm:cloud"));
    CHECK(!agent::is_ollama_cloud_model("qwen3.5:9b"));
    CHECK(!agent::make_provider("anthropic", "http://localhost:1", "m", "k")->images_stay_local());
    CHECK(agent::make_provider("custom", "http://localhost:1234/v1", "m", "")->images_stay_local());
    CHECK(!agent::make_provider("openai", "https://api.openai.com/v1", "m", "k")->images_stay_local());
}

namespace {
struct PictureModel : agent::Provider {
    bool local = false, vision = true, reject = false;
    int calls = 0, sent_images = 0;
    std::string tool_text;
    std::string id() const override { return "fake"; }
    bool supports_vision() override { return vision; }
    bool images_stay_local() override { return local; }
    agent::TestResult test() override { return {}; }
    agent::ChatResult chat(const std::vector<agent::Message>& m, const std::vector<agent::ToolSpec>&,
                           const std::atomic<bool>*) override {
        ++calls;
        agent::ChatResult r;
        r.ok = true;
        if (m.back().role != agent::Message::Role::Tool) {
            r.tool_calls = {{"c1", "look", json::object(), json()}};
            return r;
        }
        if (reject && !m.back().images.empty()) { r.ok = false; r.http_status = 400; r.error = "no pictures"; return r; }
        sent_images += (int)m.back().images.size();
        tool_text = m.back().content;
        r.text = "done";
        return r;
    }
};

struct Outcome { agent::RunResult run; std::string recorded; int captures = 0; };

Outcome run_look(PictureModel& model, bool send_to_cloud) {
    Outcome o;
    tools::Registry reg;
    tools::Tool t{"look", "", tools::schema_object(json::object()), tools::Tier::Moderate,
                  [](const json&) { return std::string("screen words"); }};
    t.run_with_images = [&](const json&, std::vector<agent::Image>& images) {
        ++o.captures;
        images.push_back({"image/png", "QUJD"});
        return std::string("screen words");
    };
    t.private_result = true;
    reg.add(t);
    agent::Agent ag(5, reg);
    agent::RunContext ctx;
    ctx.send_images_to_cloud = send_to_cloud;
    agent::RunHooks hooks;
    hooks.on_tool_result = [&](const std::string&, const std::string& res) { o.recorded = res; };
    o.run = ag.run(model, "look", ctx, hooks);
    return o;
}
}  // namespace

TEST(images_withheld_from_cloud_by_default) {
    PictureModel m;
    auto o = run_look(m, false);
    CHECK(o.run.ok && o.captures == 0 && m.sent_images == 0);
    CHECK(m.tool_text.find("turned off") != std::string::npos && m.tool_text.find("screen words") != std::string::npos);
}

TEST(images_sent_to_cloud_when_allowed_or_when_local) {
    PictureModel cloud;
    CHECK(run_look(cloud, true).run.ok && cloud.sent_images == 1);
    PictureModel local;
    local.local = true;
    CHECK(run_look(local, false).run.ok && local.sent_images == 1);
}

TEST(images_fall_back_to_text_without_vision) {
    PictureModel blind;
    blind.local = true;
    blind.vision = false;
    auto o = run_look(blind, false);
    CHECK(o.run.ok && o.captures == 0 && blind.sent_images == 0);
    CHECK(blind.tool_text.find("cannot see images") != std::string::npos);

    PictureModel refuses;
    refuses.local = true;
    refuses.reject = true;
    auto r = run_look(refuses, false);
    CHECK(r.run.ok && r.run.answer == "done" && refuses.calls == 3 && refuses.sent_images == 0);
    CHECK(refuses.tool_text.find("screen words") != std::string::npos);
}

TEST(images_and_screen_text_are_not_recorded) {
    PictureModel m;
    auto o = run_look(m, true);
    CHECK(o.recorded == "(screen contents not recorded)");
}
