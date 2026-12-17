#include "agent/skills.h"

#include <algorithm>
#include <mutex>
#include <nlohmann/json.hpp>

#include "util.h"

namespace vc::skills {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::mutex g_mu;
fs::path g_override;

fs::path storage_path() { return g_override.empty() ? app_dir() / "skills.json" : g_override; }

bool valid_text(const std::string& s, size_t max) { return !trim(s).empty() && s.size() <= max; }
}  // namespace

void set_storage_path_for_tests(const fs::path& p) { std::lock_guard<std::mutex> lk(g_mu); g_override = p; }

std::vector<Skill> defaults() {
    Skill s;
    s.id = kCreateSkillId;
    s.name = "Create skill";
    s.description = "Lets you teach the assistant new skills by voice, e.g. \"create a skill that...\".";
    s.instructions =
        "When the user asks you to create, add, teach or remember a new skill (a reusable behaviour, routine or "
        "preference), call the create_skill tool. Pick a short name, write a one-sentence description of when the "
        "skill applies, and write clear instructions addressed to yourself: which tools to call, in what order, and "
        "any preferences to respect. Ask nothing unless the request is too vague to write useful instructions. "
        "Afterwards confirm the skill's name in one short sentence.";
    s.enabled = true;
    s.builtin = true;

    Skill t;
    t.id = "create_tool";
    t.name = "Create tool";
    t.description = "Lets you give the assistant new abilities by voice, e.g. \"make a tool that...\".";
    t.instructions =
        "When the user asks for a new ability that no existing tool provides, design a plugin tool and call create_tool "
        "with ONE argument, manifest: the manifest as JSON text. Tools are JSON manifests. Choose a snake_case name "
        "(2-40 chars, a-z 0-9 _), write a precise description of what it does and when to use it, and declare parameters "
        "(types string, integer, number or boolean only; at most 10; \"required\" belongs INSIDE parameters). "
        "Prefer the simplest thing that works: if a standard executable already does the job (hostname, uname, df, whoami, "
        "open, xdg-open), use run.type=\"command\" with it instead of a script, and only use a script when real logic is "
        "needed. Only use commands and cmdlets you are sure exist; never invent one. Prefer solutions that work on every OS. Either "
        "run.type=\"script\" with language python, node or pwsh (arguments arrive as a JSON object on stdin and as "
        "VC_ARG_<NAME> environment variables; print the result), or run.type=\"command\" with an argv array per OS under "
        "windows, macos and linux. Never use a shell or chain commands; {{param}} placeholders fill a single argv element. "
        "The tool is saved with tier \"confirm\" and the user must approve its creation, so keep it minimal and safe. "
        "Compact example: {\"name\":\"open_folder\",\"description\":\"Open a folder in the file manager.\","
        "\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Folder path\"}},"
        "\"required\":[\"path\"]},\"run\":{\"type\":\"command\",\"command\":{\"windows\":[\"explorer\",\"{{path}}\"],"
        "\"macos\":[\"open\",\"{{path}}\"],\"linux\":[\"xdg-open\",\"{{path}}\"]},\"timeout_ms\":15000}}. "
        "A script run looks like \"run\":{\"type\":\"script\",\"script\":{\"language\":\"python\",\"source\":\"import sys,json;"
        "a=json.load(sys.stdin);print(a['x'])\"}}. If create_tool reports an error, fix the manifest and retry. "
        "Afterwards confirm the tool's name in one short sentence.";
    t.enabled = true;
    t.builtin = true;
    return {s, t};
}

static std::vector<Skill> load_unlocked() {
    std::vector<Skill> out;
    std::string text;
    if (read_text_file(storage_path(), text)) {
        json j = json::parse(text, nullptr, false);
        if (j.is_object() && j.contains("skills") && j["skills"].is_array()) {
            for (auto& e : j["skills"]) {
                if (!e.is_object()) continue;
                Skill s;
                s.id = e.value("id", "");
                s.name = e.value("name", "");
                s.description = e.value("description", "");
                s.instructions = e.value("instructions", "");
                s.enabled = e.value("enabled", true);
                if (s.id.empty() || s.name.empty()) continue;
                out.push_back(std::move(s));
            }
        }
    }
    // Built-ins always come first and always carry the current text; only the user's on/off choice is kept.
    std::vector<Skill> merged;
    for (auto& d : defaults()) {
        auto it = std::find_if(out.begin(), out.end(), [&](const Skill& s) { return s.id == d.id; });
        if (it != out.end()) d.enabled = it->enabled;
        merged.push_back(d);
    }
    for (auto& s : out) {
        bool is_builtin_id = std::any_of(merged.begin(), merged.end(), [&](const Skill& m) { return m.id == s.id; });
        if (!is_builtin_id && merged.size() < kMaxSkills) merged.push_back(s);
    }
    return merged;
}

static bool save_unlocked(const std::vector<Skill>& skills) {
    json arr = json::array();
    for (auto& s : skills)
        arr.push_back({{"id", s.id}, {"name", s.name}, {"description", s.description}, {"instructions", s.instructions}, {"enabled", s.enabled}});
    return write_text_file(storage_path(), json{{"version", 1}, {"skills", arr}}.dump(2));
}

std::vector<Skill> load() { std::lock_guard<std::mutex> lk(g_mu); return load_unlocked(); }
bool save(const std::vector<Skill>& s) { std::lock_guard<std::mutex> lk(g_mu); return save_unlocked(s); }

bool is_enabled(const std::string& id) {
    for (auto& s : load()) if (s.id == id) return s.enabled;
    return false;
}

std::string slugify(const std::string& name) {
    std::string out;
    bool dash = false;
    for (unsigned char c : name) {
        if (isalnum(c)) { out += (char)tolower(c); dash = false; }
        else if (!out.empty() && !dash) { out += '_'; dash = true; }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.substr(0, 40);
}

bool upsert(const Skill& in, std::string* error) {
    auto fail = [&](const char* m) { if (error) *error = m; return false; };
    if (!valid_text(in.name, 60)) return fail("The skill needs a name (up to 60 characters).");
    if (!valid_text(in.description, 300)) return fail("The skill needs a short description (up to 300 characters).");
    if (!valid_text(in.instructions, 4000)) return fail("The skill needs instructions (up to 4000 characters).");
    std::string id = in.id.empty() ? slugify(in.name) : in.id;
    if (id.empty()) return fail("The skill name must contain letters or numbers.");

    std::lock_guard<std::mutex> lk(g_mu);
    auto all = load_unlocked();
    for (auto& d : defaults())
        if (d.id == id || slugify(d.name) == id) return fail("That name is used by a built-in skill and cannot be changed.");
    Skill s = in;
    s.id = id;
    s.name = trim(in.name);
    s.description = trim(in.description);
    s.instructions = trim(in.instructions);
    s.builtin = false;
    auto it = std::find_if(all.begin(), all.end(), [&](const Skill& x) { return x.id == id; });
    if (it != all.end()) *it = s;
    else {
        if (all.size() >= kMaxSkills) return fail("Too many skills; delete one first.");
        all.push_back(s);
    }
    return save_unlocked(all) || fail("Could not save the skills file.");
}

bool remove(const std::string& id, std::string* error) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto all = load_unlocked();
    auto it = std::find_if(all.begin(), all.end(), [&](const Skill& x) { return x.id == id; });
    if (it == all.end()) { if (error) *error = "No such skill."; return false; }
    if (it->builtin) { if (error) *error = "Built-in skills cannot be deleted."; return false; }
    all.erase(it);
    return save_unlocked(all);
}

bool set_enabled(const std::string& id, bool enabled) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto all = load_unlocked();
    auto it = std::find_if(all.begin(), all.end(), [&](const Skill& x) { return x.id == id; });
    if (it == all.end()) return false;
    it->enabled = enabled;
    return save_unlocked(all);
}

std::string prompt_section(const std::vector<Skill>& skills) {
    std::string out;
    for (auto& s : skills) {
        if (!s.enabled) continue;
        out += "- " + s.name + ": " + s.description + "\n  Instructions: " + s.instructions + "\n";
    }
    if (out.empty()) return {};
    return "You have the following skills. When a request matches a skill, follow its instructions.\n" + out;
}

}  // namespace vc::skills
