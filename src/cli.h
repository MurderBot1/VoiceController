#pragma once
namespace vc {
// Handles developer/diagnostic command-line modes (--version, --detect, --provision, --selftest).
// Returns the process exit code, or -1 if argv is not a CLI invocation (normal app start).
int run_cli(int argc, wchar_t** argv);
int run_show_settings(int argc, wchar_t** argv);
int run_show_hud(int argc, wchar_t** argv);
}  // namespace vc
