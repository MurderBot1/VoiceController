// save_routine / list_routines / run_routine / delete_routine
#include "agent/routines.h"
#include "tools/builtin.h"

namespace vc::tools {
namespace {
std::string arg(const json& a, const char* k) {
    return a.is_object() && a.contains(k) && a[k].is_string() ? a[k].get<std::string>() : std::string();
}
}  // namespace

void register_routine_tools(Registry& r) {
    const Registry* reg = &r;

    Tool save;
    save.name = "save_routine";
    save.description =
        "Create or edit a routine: a named list of tool calls run together, e.g. 'gaming mode'. Saving with an existing name "
        "replaces it, so to edit one, read it with list_routines and send the complete new step list. Only when the user asks. "
        "Set a trigger only if the user asked for it to run by itself.";
    save.parameters = schema_object(
        {{"name", prop_string("Routine name the user will say, e.g. 'gaming mode'")},
         {"description", prop_string("One short sentence saying what it does")},
         {"steps", prop_string("JSON array of steps in order, using your tool names and arguments, e.g. "
                               "[{\"tool\":\"open_app\",\"args\":{\"name\":\"steam\"}},{\"tool\":\"set_volume\",\"args\":{\"level\":60}}]")},
         {"trigger_time", prop_string("Optional: run every day at this 24 hour time, HH:MM")},
         {"trigger_app", prop_string("Optional: run when this process starts, e.g. 'steam'")}},
        {"name", "steps"});
    save.tier = Tier::Confirm;
    save.auto_approve = [reg](const json& a) {
        routines::Routine x;
        return !routines::parse(a, *reg, x, nullptr);  // run() reports what is wrong; nothing is saved
    };
    save.describe = [reg](const json& a) {
        routines::Routine x, old;
        if (!routines::parse(a, *reg, x, nullptr)) return std::string("Save routine");
        return std::string(routines::find(x.name, old) ? "Replace " : "Create ") + routines::describe(x, *reg);
    };
    save.run = [reg](const json& a) -> std::string {
        routines::Routine x;
        std::string err;
        if (!routines::parse(a, *reg, x, &err) || !routines::upsert(x, &err)) return "Error: " + err;
        return "Saved routine '" + x.name + "' with " + std::to_string(x.steps.size()) + " step(s).";
    };
    r.add(std::move(save));

    Tool list;
    list.name = "list_routines";
    list.description = "List saved routines, or show the steps and trigger of one.";
    list.parameters = schema_object({{"name", prop_string("Optional: routine to show in full")}});
    list.run = [reg](const json& a) -> std::string {
        std::string name = arg(a, "name");
        if (!name.empty()) {
            routines::Routine x;
            return routines::find(name, x) ? routines::describe(x, *reg) : "Error: no routine has that name.";
        }
        std::string out;
        for (auto& x : routines::load()) out += x.name + " (" + std::to_string(x.steps.size()) + " steps)\n";
        return out.empty() ? "There are no routines yet." : out;
    };
    r.add(std::move(list));

    Tool run;
    run.name = "run_routine";
    run.description = "Run a saved routine by name. Steps that need confirmation still ask the user.";
    run.parameters = schema_object({{"name", prop_string("Routine name")}}, {"name"});
    run.tier = Tier::Moderate;
    run.run = [reg](const json& a) -> std::string {
        routines::Routine x;
        if (!routines::find(arg(a, "name"), x)) return "Error: no routine has that name.";
        return routines::run(*reg, x, false);
    };
    r.add(std::move(run));

    Tool del;
    del.name = "delete_routine";
    del.description = "Delete a saved routine, when the user asks.";
    del.parameters = schema_object({{"name", prop_string("Routine name")}}, {"name"});
    del.tier = Tier::Confirm;
    del.describe = [](const json& a) { return "Delete the routine \"" + arg(a, "name") + "\""; };
    del.run = [](const json& a) -> std::string {
        std::string err;
        return routines::remove(arg(a, "name"), &err) ? "Deleted the routine." : "Error: " + err;
    };
    r.add(std::move(del));
}

}  // namespace vc::tools
