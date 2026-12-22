#include "cli.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <string>

#include "agent/runner.h"
#include "agent/memory.h"
#include "agent/routines.h"
#include "agent/skills.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "audio/recorder.h"
#include "audio/resample.h"
#include "hw/backend_select.h"
#include "install/installer.h"
#include "hw/gpu_detect.h"
#include "install/provision.h"
#include "speech/speech_engine.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
#include "tools/registry.h"
#include "ui/confirm.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {

void out(const std::string& s) {
    static bool init = false;
    if (!init) {
        init = true;
        if (!GetStdHandle(STD_OUTPUT_HANDLE) || GetStdHandle(STD_OUTPUT_HANDLE) == INVALID_HANDLE_VALUE) AttachConsole(ATTACH_PARENT_PROCESS);
    }
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    std::string line = s + "\r\n";
    DWORD w;
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, line.data(), (DWORD)line.size(), &w, nullptr);
    log("%s", s.c_str());
}

Config cli_config(int argc, wchar_t** argv) {
    Config cfg = Config::load();
    for (int i = 1; i + 1 < argc; ++i)
        if (std::wstring(argv[i]) == L"--backend") cfg.backend_override = narrow(argv[i + 1]);
    return cfg;
}

int cmd_detect(const Config& cfg) {
    auto hw = detect_hardware();
    out(describe_hardware(hw));
    std::string chain;
    for (Backend b : plan_backends(hw, cfg)) chain += std::string(chain.empty() ? "" : " -> ") + backend_name(b);
    out("backend plan: " + chain);
    return 0;
}

int cmd_provision(const Config& cfg) {
    auto hw = detect_hardware();
    auto chain = plan_backends(hw, cfg);
    std::string err, last;
    auto progress = [&](const std::string& what, double f) {
        char buf[64];
        snprintf(buf, sizeof(buf), " %3.0f%%", f * 100);
        std::string line = what + (f >= 0 ? buf : "");
        if (what != last || f < 0 || (int)(f * 20) % 5 == 0) { out(line); last = what; }
    };
    bool any = false;
    for (Backend b : chain) {
        out(std::string("runtime pack: ") + backend_label(b));
        if (provision::install_pack(b, progress, nullptr, &err)) { any = true; break; }
        out("  unavailable: " + err);
        if (b == Backend::Cpu) break;
    }
    if (!any) return 2;
    if (!provision::install_stt(progress, nullptr, &err)) { out("STT model failed: " + err); return 3; }
    if (!provision::install_tts(progress, nullptr, &err)) { out("TTS model failed: " + err); return 4; }
    out("provisioning complete");
    return 0;
}

int cmd_selftest(const Config& cfg) {
    auto hw = detect_hardware();
    out(describe_hardware(hw));
    auto chain = plan_backends(hw, cfg);
    SpeechEngine eng;
    auto t0 = std::chrono::steady_clock::now();
    auto r = eng.init(chain, true);
    auto ms = [&] { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
    if (!r.ok) { out("INIT FAILED: " + r.error); return 2; }
    out(std::string("backend: ") + backend_label(r.backend) + "  (init " + std::to_string(ms()) + " ms)");

    const std::string phrase = "Turn the volume down to thirty percent.";
    std::vector<float> speech;
    int rate = 0;
    t0 = std::chrono::steady_clock::now();
    if (!eng.synthesize(phrase, 3, 1.0f, speech, rate)) { out("TTS FAILED"); return 3; }
    out("TTS ok: " + std::to_string(speech.size() / (double)rate) + " s of audio in " + std::to_string(ms()) + " ms");
    write_wav16((app_dir() / L"selftest.wav").wstring(), speech, rate);

    auto pcm16 = resample_linear(speech, rate, 16000);
    t0 = std::chrono::steady_clock::now();
    std::string text = eng.transcribe(pcm16);
    out("STT first call (" + std::to_string(ms()) + " ms): \"" + text + "\"");
    for (int i = 0; i < 3; ++i) {
        t0 = std::chrono::steady_clock::now();
        eng.transcribe(pcm16);
        out("STT warm call " + std::to_string(i + 1) + ": " + std::to_string(ms()) + " ms");
    }
    out("expected: \"" + phrase + "\"");
    return text.empty() ? 4 : 0;
}

int cmd_tool(int argc, wchar_t** argv) {
    if (argc < 3) { out("usage: --tool <name> [json-args]"); return 1; }
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    plugins::load_into(reg);
    mcp::Manager servers(reg);
    servers.reload();
    servers.wait_settled(90000);
    for (auto& s : servers.state().servers)
        if (s.state == "error") out("mcp server " + s.name + ": " + s.message);
    std::string name = narrow(argv[2]);
    if (name == "list") {
        for (auto& s : reg.specs()) out(s.name + " - " + s.description);
        return 0;
    }
    const tools::Tool* t = reg.find(name);
    if (!t) { out("unknown tool: " + name); return 2; }
    nlohmann::json args = nlohmann::json::object();
    if (argc >= 4) {
        args = nlohmann::json::parse(narrow(argv[3]), nullptr, false);
        if (!args.is_object()) { out("arguments must be a JSON object"); return 1; }
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    out(t->run(args));
    return 0;
}

int cmd_ask(const Config& cfg, int argc, wchar_t** argv) {
    std::string text;
    bool yes = false;
    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--yes") yes = true;
        else if (a == L"--backend") { ++i; }
        else text += (text.empty() ? "" : " ") + narrow(a);
    }
    if (text.empty()) { out("usage: --ask <text> [--yes]"); return 1; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    plugins::load_into(reg);
    mcp::Manager servers(reg);
    servers.reload();
    servers.wait_settled(90000);
    for (auto& s : servers.state().servers)
        if (s.state == "error") out("mcp server " + s.name + ": " + s.message);
    auto provider = agent::make_provider(cfg.provider, cfg.base_url, cfg.model, secrets::get_key(cfg.provider));
    agent::Agent ag(cfg.max_tool_steps, reg);
    agent::RunHooks hooks;
    hooks.on_tool = [](const std::string&, const std::string& s) { out("  tool: " + s); };
    hooks.confirm = [&](const std::string& what) { out("  confirm needed: " + what + (yes ? " -> allowed (--yes)" : " -> denied")); return yes; };
    auto t0 = std::chrono::steady_clock::now();
    agent::RunContext ctx;
    ctx.skills_text = skills::prompt_section(skills::load()) + memory::prompt_section() + routines::prompt_section();  // same skill instructions the app gives the assistant
    ctx.send_images_to_cloud = cfg.send_screenshots_to_cloud;
    ctx.select_tools = cfg.select_tools;
    auto r = ag.run(*provider, text, ctx, hooks);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    out(r.ok ? "answer (" + std::to_string(ms) + " ms): " + r.answer : "ERROR: " + r.error);
    return r.ok ? 0 : 5;
}

// Child-process benchmark: warm STT latency on one backend. Printed as "BENCH_MS <n>".
int cmd_bench(int argc, wchar_t** argv) {
    Backend b = Backend::Cpu;
    if (argc < 3 || !backend_from_name(narrow(argv[2]), &b)) { out("usage: --bench <cuda|directml|cpu>"); return 1; }
    SpeechEngine eng;
    auto r = eng.init({b}, true);
    if (!r.ok || r.backend != b) { out("BENCH_FAIL " + r.error); return 2; }
    std::vector<float> speech;
    int rate = 0;
    if (!eng.synthesize("Open notepad and type hello world, then turn the volume down to thirty percent.", 3, 1.0f, speech, rate)) {
        out("BENCH_FAIL tts");
        return 3;
    }
    auto pcm = resample_linear(speech, rate, 16000);
    eng.transcribe(pcm);  // warm-up (graph compilation, allocator)
    std::vector<long long> t;
    for (int i = 0; i < 3; ++i) {
        auto t0 = std::chrono::steady_clock::now();
        eng.transcribe(pcm);
        t.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(t.begin(), t.end());
    out("BENCH_MS " + std::to_string(t[1]));
    return 0;
}

int cmd_say(int argc, wchar_t** argv) {
    if (!install::is_dev_build()) { out("--say is only available in development builds"); return 1; }
    std::string text;
    for (int i = 2; i < argc; ++i) text += (text.empty() ? "" : " ") + narrow(argv[i]);
    HWND w = FindWindowW(L"VoiceControllerMain", nullptr);
    if (!w || text.empty()) { out(w ? "usage: --say <text>" : "VoiceController is not running"); return 1; }
    COPYDATASTRUCT cds{0x56434D53, (DWORD)text.size(), text.data()};
    SendMessageW(w, WM_COPYDATA, 0, (LPARAM)&cds);
    out("sent");
    return 0;
}

int cmd_show_confirm() {
    bool allowed = show_confirm_dialog(GetModuleHandleW(nullptr), L"Run PowerShell:\nRemove-Item C:\\Temp\\old-logs -Recurse");
    out(allowed ? "ALLOWED" : "DENIED");
    return 0;
}

}  // namespace

int run_cli(int argc, wchar_t** argv) {
    if (argc < 2) return -1;
    std::wstring a = argv[1];
    if (a == L"--version") { out(std::string("VoiceController ") + VC_VERSION_STRING); return 0; }
    if (a == L"--detect") return cmd_detect(cli_config(argc, argv));
    if (a == L"--provision") return cmd_provision(cli_config(argc, argv));
    if (a == L"--selftest") return cmd_selftest(cli_config(argc, argv));
    if (a == L"--tool") return cmd_tool(argc, argv);
    if (a == L"--bench") return cmd_bench(argc, argv);
    if (a == L"--show-confirm") return cmd_show_confirm();
    if (a == L"--say") return cmd_say(argc, argv);
    if (a == L"--show-settings") return run_show_settings(argc, argv);
    if (a == L"--show-hud") return run_show_hud(argc, argv);
    if (a == L"--ask") return cmd_ask(cli_config(argc, argv), argc, argv);
    return -1;
}

}  // namespace vc
