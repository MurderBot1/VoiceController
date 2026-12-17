#include <filesystem>

#include "agent/runner.h"
#include "agent/skills.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"

using namespace vc;
namespace fs = std::filesystem;
using vc::tools::json;

namespace {
// Redirects skill storage to a fresh temp file for the duration of a test.
struct TempSkills {
    fs::path path;
    TempSkills() {
        path = fs::temp_directory_path() / "vc_test_skills.json";
        std::error_code ec;
        fs::remove(path, ec);
        skills::set_storage_path_for_tests(path);
    }
    ~TempSkills() {
        skills::set_storage_path_for_tests({});
        std::error_code ec;
        fs::remove(path, ec);
    }
};
}  // namespace

TEST(skills_start_with_only_the_builtin_skills) {
    TempSkills t;
    auto all = skills::load();
    CHECK(all.size() == 2);
    CHECK(all[0].id == "create_skill" && all[0].name == "Create skill" && all[0].builtin && all[0].enabled);
    CHECK(all[1].id == "create_tool" && all[1].name == "Create tool" && all[1].builtin && all[1].enabled);
    CHECK(all[1].instructions.size() < 2500);
    CHECK(skills::is_enabled("create_skill") && skills::is_enabled("create_tool"));
}

TEST(skills_upsert_remove_and_persist) {
    TempSkills t;
    skills::Skill s;
    s.name = "Morning routine";
    s.description = "When the user says good morning.";
    s.instructions = "Open the calendar, then report the weather.";
    std::string err;
    CHECK(skills::upsert(s, &err));
    auto all = skills::load();
    CHECK(all.size() == 3 && all[2].id == "morning_routine" && !all[2].builtin);

    s.instructions = "Updated.";
    CHECK(skills::upsert(s, &err));  // same name -> update, not duplicate
    all = skills::load();
    CHECK(all.size() == 3 && all[2].instructions == "Updated.");

    CHECK(skills::remove("morning_routine", &err));
    CHECK(skills::load().size() == 2);
    CHECK(!skills::remove("create_skill", &err));
    CHECK(!skills::remove("create_tool", &err));  // built-ins cannot be deleted
    CHECK(!skills::remove("nope", &err));
}

TEST(skills_validation_and_builtin_protection) {
    TempSkills t;
    std::string err;
    skills::Skill s;
    CHECK(!skills::upsert(s, &err));  // empty
    s.name = "X"; s.description = "d"; s.instructions = "";
    CHECK(!skills::upsert(s, &err));
    s.instructions = "ok";
    s.name = "Create skill";  // collides with the built-in
    CHECK(!skills::upsert(s, &err));
    s.name = "Create tool";
    CHECK(!skills::upsert(s, &err));
    s.name = "!!!";
    CHECK(!skills::upsert(s, &err));  // no letters/numbers
    s.name = "Valid";
    s.instructions = std::string(4001, 'a');
    CHECK(!skills::upsert(s, &err));
}

TEST(skills_enable_flag_survives_reload_and_builtin_text_is_current) {
    TempSkills t;
    CHECK(skills::set_enabled("create_skill", false));
    CHECK(!skills::is_enabled("create_skill"));
    auto all = skills::load();
    CHECK(all.size() == 2 && !all[0].enabled && all[1].enabled && all[0].instructions == skills::defaults()[0].instructions);
    CHECK(skills::prompt_section(all).find("Create tool") != std::string::npos);
    CHECK(skills::set_enabled("create_tool", false));
    all = skills::load();
    CHECK(!all[1].enabled && all[1].instructions == skills::defaults()[1].instructions);
    CHECK(skills::prompt_section(all).empty());  // disabled skills add nothing to the prompt
}

TEST(skills_prompt_section) {
    TempSkills t;
    skills::Skill s;
    s.name = "Focus mode"; s.description = "When asked to focus."; s.instructions = "Mute audio and close Slack.";
    CHECK(skills::upsert(s, nullptr));
    auto text = skills::prompt_section(skills::load());
    CHECK(text.find("Create skill") != std::string::npos && text.find("Focus mode") != std::string::npos);
    CHECK(text.find("Mute audio and close Slack.") != std::string::npos);
    agent::RunContext ctx;
    ctx.skills_text = text;
    CHECK(agent::build_system_prompt(ctx).find("Focus mode") != std::string::npos);
}

TEST(skills_slugify) {
    CHECK(skills::slugify("Morning Routine!") == "morning_routine");
    CHECK(skills::slugify("  a  b ") == "a_b");
    CHECK(skills::slugify("???").empty());
}

TEST(create_skill_tool_creates_and_is_gated_by_its_skill) {
    TempSkills t;
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    auto* tool = reg.find("create_skill");
    CHECK(tool != nullptr);
    if (!tool) return;
    auto r = tool->run({{"name", "Greeter"}, {"description", "When greeted."}, {"instructions", "Say hello back."}});
    CHECK(r.find("Created skill 'Greeter'") == 0);
    CHECK(skills::load().size() == 3);
    CHECK(tool->run({{"name", "Create skill"}, {"description", "d"}, {"instructions", "i"}}).find("Error") == 0);

    skills::set_enabled("create_skill", false);
    CHECK(reg.find("create_skill") == nullptr);  // hidden from the model while the skill is switched off
    bool listed = false;
    for (auto& sp : reg.specs()) if (sp.name == "create_skill") listed = true;
    CHECK(!listed);
}
