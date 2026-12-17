// Controlled shell: run_powershell (confirmation required unless the command is a recognised read-only query)
#include <windows.h>
#include <wincrypt.h>

#include <regex>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "util.h"

namespace vc::tools {
namespace {

std::string base64_utf16(const std::wstring& w) {
    DWORD n = 0;
    CryptBinaryToStringW((const BYTE*)w.data(), (DWORD)(w.size() * sizeof(wchar_t)), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
    std::wstring out(n, L'\0');
    CryptBinaryToStringW((const BYTE*)w.data(), (DWORD)(w.size() * sizeof(wchar_t)), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &n);
    out.resize(n);
    return narrow(out);
}

}  // namespace

// A command may skip confirmation only if it is a single Get-* query, optionally piped through
// harmless formatting cmdlets, with no variables, sub-expressions, redirection or command chaining.
bool is_readonly_powershell(const std::string& cmd) {
    static const std::regex bad(R"([;&><`$(){}\n\r])");
    if (std::regex_search(cmd, bad)) return false;
    static const std::regex ok(
        R"(^\s*Get-[A-Za-z]+(\s+-?[A-Za-z0-9_\\:\./*'"-]+)*(\s*\|\s*(Select-Object|Sort-Object|Format-List|Format-Table|Measure-Object|Select-String)(\s+-?[A-Za-z0-9_\\:\./*'",-]+)*)*\s*$)",
        std::regex::icase);
    return std::regex_match(cmd, ok);
}

void register_shell_tools(Registry& r) {
    r.add({"run_powershell",
           "Run a PowerShell command and return its output. Use only when no dedicated tool fits. The user must approve it unless it is a read-only Get-* query.",
           schema_object({{"command", prop_string("The PowerShell command")}}, {"command"}), Tier::Confirm,
           [](const json& a) -> std::string {
               std::string cmd = a.value("command", "");
               if (trim(cmd).empty()) return "Error: empty command";
               std::wstring script = L"[Console]::OutputEncoding=[Text.Encoding]::UTF8; $ProgressPreference='SilentlyContinue'; " + widen(cmd);
               std::wstring line = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + widen(base64_utf16(script));
               auto res = run_process_capture(line, 20000, 3000);
               if (!res.started) return "Error: could not start PowerShell";
               std::string out = res.output.empty() ? "(no output)" : res.output;
               if (res.timed_out) return "Timed out after 20 s. Partial output:\n" + out;
               return (res.exit_code ? "Exit code " + std::to_string(res.exit_code) + "\n" : "") + out;
           },
           [](const json& a) { return "Run PowerShell:\n" + clip(a.value("command", ""), 400); },
           [](const json& a) { return is_readonly_powershell(a.value("command", "")); }});
}

}  // namespace vc::tools
