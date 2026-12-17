// create_skill: lets the assistant save a new skill (only offered while the built-in "Create skill" is enabled)
#include "agent/skills.h"
#include "tools/builtin.h"
#include "util.h"

namespace vc::tools {

void register_skill_tools(Registry& r) {
    Tool t;
    t.name = "create_skill";
    t.description =
        "Save a new reusable skill for the assistant. Use when the user asks to create, add or teach a skill. "
        "The instructions are guidance for yourself that will be applied to future requests.";
    t.parameters = schema_object({{"name", prop_string("Short skill name, e.g. 'Morning routine'")},
                                  {"description", prop_string("One sentence: when this skill applies")},
                                  {"instructions", prop_string("Clear step-by-step guidance for yourself: which tools to call, in what order, and any preferences")}},
                                 {"name", "description", "instructions"});
    t.tier = Tier::Moderate;
    t.available = [] { return skills::is_enabled(skills::kCreateSkillId); };
    t.run = [](const json& a) -> std::string {
        skills::Skill s;
        s.name = a.value("name", "");
        s.description = a.value("description", "");
        s.instructions = a.value("instructions", "");
        std::string err;
        if (!skills::upsert(s, &err)) return "Error: " + err;
        return "Created skill '" + trim(s.name) + "'. It is enabled and visible in Settings > Skills.";
    };
    r.add(std::move(t));
}

}  // namespace vc::tools
