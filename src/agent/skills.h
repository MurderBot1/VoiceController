#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace vc::skills {

// A skill is a reusable set of instructions the assistant follows when a request matches it.
// Enabled skills are added to the system prompt. Stored in %LOCALAPPDATA%\VoiceController\skills.json.
struct Skill {
    std::string id;           // stable slug, e.g. "create_skill"
    std::string name;         // display name, e.g. "Create skill"
    std::string description;  // one sentence: when this skill applies
    std::string instructions; // guidance written to the assistant
    bool enabled = true;
    bool builtin = false;     // built-in skills cannot be edited or deleted (only switched off)
};

constexpr const char* kCreateSkillId = "create_skill";
constexpr size_t kMaxSkills = 50;

// The skills every install starts with (currently only "Create skill").
std::vector<Skill> defaults();

// Loads the user's skills; built-in skills are always present and up to date, keeping the user's enabled flag.
std::vector<Skill> load();
bool save(const std::vector<Skill>& skills);

bool is_enabled(const std::string& id);

// Adds a new user skill or updates an existing user skill with the same id. Fails for built-in ids and invalid input.
bool upsert(const Skill& skill, std::string* error);
bool remove(const std::string& id, std::string* error);
bool set_enabled(const std::string& id, bool enabled);

std::string slugify(const std::string& name);

// Text appended to the system prompt for all enabled skills ("" when none).
std::string prompt_section(const std::vector<Skill>& skills);

// Tests redirect storage to a temp file; pass an empty path to restore the default.
void set_storage_path_for_tests(const std::filesystem::path& p);

}  // namespace vc::skills
