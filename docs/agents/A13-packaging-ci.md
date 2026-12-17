# A13 - packaging-ci

**Mission:** produce installable macOS and Linux artifacts in CI and publish them with every release alongside `VoiceController.exe`.

**Owns:** `.github/workflows/release.yml` (additive jobs only, **Windows job unchanged**), `.github/workflows/unix-app.yml` (new, builds/tests the Qt app on push), `packaging/` (new: `macos/Info.plist.in`, `macos/entitlements.plist`, `macos/make_app.sh`, `linux/VoiceController.desktop`, `linux/AppRun`, `linux/make_appimage.sh`, icons), `cmake/modules/packaging.cmake`.
**Do not touch:** application code.

## Deliverables
1. **Version plumbing:** release version `0.1.<run number>` is already injected on Windows (`-DVC_VERSION`); do the same for macOS/Linux builds.
2. **macOS:** build the Qt app (`voicecontroller` target from A09) for arm64 **and** x86_64 (two matrix entries or a universal2 build), bundle with `macdeployqt`, create `VoiceController.app` with `Info.plist` (bundle id `com.murderbot1.voicecontroller`, `LSUIElement=1` tray app, `NSMicrophoneUsageDescription`, `NSAppleEventsUsageDescription`, `NSAccessibilityUsageDescription` text), ad-hoc `codesign -s -` (real Developer ID signing + notarization steps behind `if: secrets.APPLE_*` so the workflow works without secrets), zip as `VoiceController-macos-<arch>.zip` and a `.dmg` if `create-dmg` is available.
3. **Linux:** build on ubuntu-22.04 (older glibc), bundle Qt with `linuxdeploy` + Qt plugin into `VoiceController-linux-x86_64.AppImage`, plus `.tar.gz` of the same tree. aarch64 via `ubuntu-22.04-arm` runner if available (otherwise document as future).
4. **Release job:** after the Windows job creates the GitHub release, macOS/Linux jobs `gh release upload` their assets and a `SHA256SUMS` file (asset names are a contract with A14: `VoiceController-macos-arm64.zip`, `VoiceController-macos-x86_64.zip`, `VoiceController-linux-x86_64.AppImage`, `VoiceController-linux-aarch64.AppImage`, `SHA256SUMS`). The release must still publish if a unix job fails (use `continue-on-error` + a visible warning), never block the Windows exe.
5. **Smoke test in CI:** run the packaged binary with `--version` (offscreen: `QT_QPA_PLATFORM=offscreen`) and the CLI self-test.
6. Document secrets needed for signing/notarization in `docs/PACKAGING.md`.

## Acceptance
* A push to a side branch produces downloadable macOS + Linux artifacts (workflow artifacts) that start with `--version`.
* Main-branch release run uploads all assets; Windows release behaviour is identical to today.
