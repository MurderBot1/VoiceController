#include "cli.h"

#include <windows.h>

#include <chrono>
#include <string>

#include "audio/recorder.h"
#include "audio/resample.h"
#include "hw/backend_select.h"
#include "hw/gpu_detect.h"
#include "install/provision.h"
#include "speech/speech_engine.h"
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
    out("STT (" + std::to_string(ms()) + " ms): \"" + text + "\"");
    out("expected: \"" + phrase + "\"");
    return text.empty() ? 4 : 0;
}

}  // namespace

int run_cli(int argc, wchar_t** argv) {
    if (argc < 2) return -1;
    std::wstring a = argv[1];
    if (a == L"--version") { out(std::string("VoiceController ") + VC_VERSION_STRING); return 0; }
    if (a == L"--detect") return cmd_detect(cli_config(argc, argv));
    if (a == L"--provision") return cmd_provision(cli_config(argc, argv));
    if (a == L"--selftest") return cmd_selftest(cli_config(argc, argv));
    return -1;
}

}  // namespace vc
