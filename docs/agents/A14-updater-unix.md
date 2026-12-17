# A14 - updater-unix

**Mission:** make auto-update, install/autostart and single-instance work on macOS and Linux (today they are Windows-only: `src/update/updater.*`, `src/install/installer.*`, mutex in `main.cpp`).

**Owns:** `src/update/updater.cpp/.h` (make asset selection OS/arch aware; keep Windows behaviour), `src/posix/installer_unix.cpp`, `src/posix/single_instance_unix.cpp`, `src/posix/self_update_unix.cpp`, `src/install/installer.h` (additive), `cmake/modules/updater.cmake`, `tests/portable/test_updater_assets.cpp`, `tests/unix/test_installer_unix.cpp`.
**Do not touch:** the Qt UI (A09/A10 call your API), Windows installer code paths.

## Deliverables
1. **Asset selection:** `updater::pick_asset(release, os, arch)` pure function: Windows `VoiceController.exe`; macOS `VoiceController-macos-<arch>.zip`; Linux `VoiceController-linux-<arch>.AppImage`; checksum from `SHA256SUMS` or GitHub's `digest`. `UpdateInfo` gains `asset_name`, `asset_url`, `sha256`. `check_latest` keeps working for Windows; unit-test with recorded release JSON for all three OSes.
2. **Self-update (non-Windows):** download -> verify SHA-256 -> stage next to the install; **Linux AppImage:** atomically replace the AppImage file (rename over, keep `.old`), re-exec; **macOS:** unzip the new `.app` to a temp dir, verify code signature if present, replace the bundle (move old to `.old`, move new in), relaunch via `open -n`; roll back on failure. Same "apply only when idle" contract as Windows (the caller checks `Assistant::idle()`).
3. **Install location + autostart:** macOS: `~/Applications/VoiceController.app` optional (running from `/Applications` or anywhere is allowed), **LaunchAgent** `~/Library/LaunchAgents/com.murderbot1.voicecontroller.plist` for "Start at login"; Linux: **XDG autostart** `~/.config/autostart/voicecontroller.desktop` and a `~/.local/share/applications/voicecontroller.desktop` launcher entry. API: `install::set_autostart(bool)`, `install::autostart_enabled()` (same as Windows).
4. **Single instance:** POSIX advisory lock file (`flock`) in the runtime dir + a Unix-domain socket so a second launch can ask the first to show Settings; macOS also via `NSRunningApplication` if called from Objective-C++ (optional).
5. Dev-build rule stays: version `0.0.0` never self-updates.

## Acceptance
* Headless tests: asset picking for each OS/arch, checksum verification, staging + rollback in a temp dir with fake files, autostart file contents (written to a temp HOME), lock-file behaviour with two processes.
* Manual QA: update from release N to N+1 on macOS (arm64) and Linux AppImage; autostart toggles; second launch focuses the first.
