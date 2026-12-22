// voicecontroller_cli: console front end for the portable VoiceController core (Windows, macOS, Linux).
// No voice input/HUD yet; it drives the same agent, tools and providers as the Windows app from the command line.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "agent/memory.h"
#include "agent/routines.h"
#include "agent/runner.h"
#include "agent/types.h"
#include "app/config.h"
#include "app/secrets.h"
#include "platform/sysinfo.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
#include "tools/portable_tools.h"
#include "tools/registry.h"
#include "util.h"
#include "version.h"

using namespace vc;

namespace {

void out(const std::string& s) { std::cout << s << std::endl; }

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

// Config file values, overridden by VC_PROVIDER / VC_MODEL / VC_BASE_URL.
Config effective_config() {
    Config c = Config::load();
    std::string provider = env("VC_PROVIDER");
    if (!provider.empty() && provider != c.provider) {
        c.provider = provider;  // a different provider needs its own endpoint/model defaults unless also overridden
        c.base_url = Config::default_base_url(provider);
        c.model = Config::default_model(provider);
    }
    if (!env("VC_BASE_URL").empty()) c.base_url = env("VC_BASE_URL");
    if (!env("VC_MODEL").empty()) c.model = env("VC_MODEL");
    return c;
}

std::string api_key(const Config& c) {
    std::string k = env("VC_API_KEY");
    return k.empty() ? secrets::get_key(c.provider) : k;
}

int usage() {
    out("voicecontroller_cli " VC_VERSION_STRING "\n"
        "usage:\n"
        "  --version                       print the version\n"
        "  --detect                        OS, architecture, CPU count and RAM\n"
        "  --config-path                   path of config.json (data dir: " + app_dir().string() + ")\n"
        "  --set-github-token              save the GitHub token read from stdin (empty removes it)\n"
        "  --tool list                     list the built-in tools of this platform\n"
        "  --tool <name> [json-args]       run one tool\n"
        "  --ask \"<text>\" [--yes]          run the agent against the configured provider\n"
        "env: VC_PROVIDER, VC_MODEL, VC_BASE_URL, VC_API_KEY, VC_DATA_DIR (macOS/Linux)");
    return 1;
}

int cmd_detect() {
    auto s = platform::system_info();
    out("os: " + s.os);
    out("arch: " + s.arch);
    out("cpus: " + std::to_string(s.cpu_count));
    char ram[64];
    snprintf(ram, sizeof(ram), "ram: %.1f GB", (double)s.ram_bytes / 1073741824.0);
    out(ram);
    return 0;
}

int cmd_tool(const std::vector<std::string>& args) {
    if (args.size() < 2) { out("usage: --tool list|<name> [json-args]"); return 1; }
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    plugins::load_into(reg);
    mcp::Manager servers(reg);
    servers.reload();
    servers.wait_settled(90000);
    for (auto& s : servers.state().servers)
        if (s.state == "error") out("mcp server " + s.name + ": " + s.message);
    if (args[1] == "list") {
        for (auto& s : reg.specs()) out(s.name + " - " + s.description);
        return 0;
    }
    const tools::Tool* t = reg.find(args[1]);
    if (!t) { out("unknown tool: " + args[1]); return 2; }
    nlohmann::json a = nlohmann::json::object();
    if (args.size() >= 3) {
        a = nlohmann::json::parse(args[2], nullptr, false);
        if (!a.is_object()) { out("arguments must be a JSON object"); return 1; }
    }
    out(t->run(a));
    return 0;
}

int cmd_ask(const std::vector<std::string>& args) {
    std::string text;
    bool yes = false;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--yes") yes = true;
        else text += (text.empty() ? "" : " ") + args[i];
    }
    if (text.empty()) { out("usage: --ask <text> [--yes]"); return 1; }
    Config cfg = effective_config();
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    plugins::load_into(reg);
    mcp::Manager servers(reg);
    servers.reload();
    servers.wait_settled(90000);
    for (auto& s : servers.state().servers)
        if (s.state == "error") out("mcp server " + s.name + ": " + s.message);
    auto provider = agent::make_provider(cfg.provider, cfg.base_url, cfg.model, api_key(cfg));
    agent::Agent ag(cfg.max_tool_steps, reg);
    agent::RunHooks hooks;
    hooks.on_tool = [](const std::string&, const std::string& s) { out("  tool: " + s); };
    hooks.confirm = [&](const std::string& what) {
        out("  confirm needed: " + what + (yes ? " -> allowed (--yes)" : " -> denied"));
        return yes;
    };
    auto t0 = std::chrono::steady_clock::now();
    agent::RunContext ctx{"", "", memory::prompt_section() + routines::prompt_section()};
    ctx.select_tools = cfg.select_tools;
    auto r = ag.run(*provider, text, ctx, hooks);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    out(r.ok ? "answer (" + std::to_string(ms) + " ms): " + r.answer : "ERROR: " + r.error);
    return r.ok ? 0 : 5;
}

}  // namespace

// Note: on Windows main() receives arguments in the ANSI code page; non-ASCII --ask text is only reliable on macOS/Linux.
int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args[0] == "--help" || args[0] == "-h") return usage();
    const std::string& a = args[0];
    if (a == "--version") { out(std::string("VoiceController ") + VC_VERSION_STRING); return 0; }
    if (a == "--detect") return cmd_detect();
    if (a == "--config-path") { out((app_dir() / "config.json").string()); return 0; }
    if (a == "--tool") return cmd_tool(args);
    if (a == "--set-github-token") {  // from stdin, so the token is never on a command line
        std::string token;
        std::getline(std::cin, token);
        token = trim(token);
        if (!secrets::set_key("github", token)) { out("could not save the token"); return 1; }
        out(token.empty() ? "GitHub token removed" : "GitHub token saved");
        return 0;
    }
    if (a == "--ask") return cmd_ask(args);
    return usage();
}
