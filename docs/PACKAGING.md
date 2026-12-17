# Packaging and CI (macOS / Linux)

How VoiceController is built, packaged and published for macOS and Linux. Windows packaging is unchanged:
`build.ps1` builds `VoiceController.exe`, and `.github/workflows/release.yml`'s `build-release` job publishes
`VoiceController.exe` + `VoiceController.exe.sha256` exactly as before.

## Release assets (contract with the updater, A14)

| Platform | Arch | Release asset |
|---|---|---|
| macOS | arm64 | `VoiceController-macos-arm64.zip` (contains `VoiceController.app`) |
| macOS | x86_64 | `VoiceController-macos-x86_64.zip` (contains `VoiceController.app`) |
| Linux | x86_64 | `VoiceController-linux-x86_64.AppImage` |
| Linux | aarch64 | `VoiceController-linux-aarch64.AppImage` |
| all unix assets | - | `SHA256SUMS` (`<sha256>  <filename>` per line, GNU `sha256sum` format) |

Additional best-effort assets (not part of the updater contract): `VoiceController-macos-<arch>.dmg` and
`VoiceController-linux-<arch>.tar.gz` (the AppDir tree used to build the AppImage). `SHA256SUMS` covers every unix
asset that was uploaded. The Windows exe keeps its own `VoiceController.exe.sha256` from the Windows job.

## Workflows

### `.github/workflows/unix-app.yml` (new)

Runs on every push, pull request and manual dispatch. Builds, tests, packages and uploads **workflow artifacts**
(never a GitHub Release):

| Job | Runner | Arch | Artifact |
|---|---|---|---|
| `linux` | `ubuntu-22.04` | x86_64 | `unix-app-linux-x86_64` |
| `linux` | `ubuntu-22.04-arm` | aarch64 | `unix-app-linux-aarch64` |
| `macos` | `macos-15` | arm64 | `unix-app-macos-arm64` |
| `macos` | `macos-15-intel` | x86_64 | `unix-app-macos-x86_64` |

Linux installs `qt6-base-dev`, `qt6-qpa-plugins` and the X11 test dependencies requested by A08
(`xvfb`, `xauth`, `libxtst-dev`, `libxtst6`, `libx11-dev`, `libxi-dev`, `libxkbcommon-dev`, plus XCB runtime libs
and Mesa GL headers). macOS installs Homebrew `qt@6`.

The workflow configures with `-DCMAKE_BUILD_TYPE=Release -DVC_VERSION=0.0.0 -DVC_BUILD_QT=ON`, runs
`cmake --build build --parallel` and `ctest --test-dir build --output-on-failure`. Each job then:

1. runs `build/voicecontroller_cli --version`;
2. if the `voicecontroller` target exists: runs `QT_QPA_PLATFORM=offscreen build/voicecontroller --version`;
3. packages with `packaging/macos/make_app.sh` or `packaging/linux/make_appimage.sh`;
4. smoke-tests the **packaged** artifact with `--version` (`QT_QPA_PLATFORM=offscreen`, and
   `APPIMAGE_EXTRACT_AND_RUN=1` for the AppImage so FUSE is not required);
5. uploads `dist/*`.

**Before A09 lands:** if `cmake/modules/qt.cmake` has not defined the `voicecontroller` target yet, the workflow logs
an annotation warning (`::warning::voicecontroller target is not defined yet ...`) and still builds/tests the portable
targets, keeping branch CI green. Packaging and the Qt smoke tests are skipped in that case.

### `.github/workflows/release.yml` (additive jobs only)

* `build-release` (Windows) is **byte-for-byte unchanged** and still runs first, creating the release `v0.1.<run>`
  with `VoiceController.exe` and `VoiceController.exe.sha256`.
* `package-unix` is a 4-entry matrix (same runners/arches as above) that builds, tests, packages and smoke-tests
  the unix artifacts, then uploads them as workflow artifacts named `release-<artifact>`. It has
  `continue-on-error: true` and `fail-fast: false`, so one failing arch never cancels or blocks others, and a unix
  failure never blocks the Windows exe or the GitHub release. A failed job prints a `::warning::` annotation.
* `publish-unix` runs after both `build-release` and `package-unix` (`if: always() && needs.build-release.result == 'success'`).
  It warns if any unix job failed, downloads the available `release-*` artifacts, writes `SHA256SUMS`, and uploads
  `VoiceController-*` + `SHA256SUMS` to release `v0.1.<run>` with `gh release upload --clobber`. It waits for the
  release implicitly through `needs: build-release`.

Version plumbing: all jobs use `VERSION: 0.1.${{ github.run_number }}` and pass `-DVC_VERSION="$VERSION"`. On
macOS the same value fills `CFBundleShortVersionString` / `CFBundleVersion` in `Info.plist`; the binary reports it
through the generated `version.h` (`--version`). Local builds default to `0.0.0`, which never self-updates.

## Qt app contract (with A09)

* `cmake/modules/qt.cmake` defines target `voicecontroller`, producing the executable at `build/voicecontroller`
  (Unix Makefiles/Ninja; single-config generators). `voicecontroller --version` prints the version and exits 0
  without needing a display (with `QT_QPA_PLATFORM=offscreen`).
* `cmake/modules/packaging.cmake` (A13, auto-included on non-Windows) declares `option(VC_BUILD_QT ... ON)` and
  passes the project version. `qt.cmake` may return early when `VC_BUILD_QT` is OFF. All packaging scripts read
  `build/voicecontroller`; if the target is absent the CI warnings above appear.
* `cmake/modules/packaging.cmake` also provides `cmake --install` rules: `bin/voicecontroller` (+ desktop file,
  hicolor icons, udev rule on Linux) and `./voicecontroller` on macOS. These are convenience rules; the scripts
  below do their own staging because Qt needs `macdeployqt` / `linuxdeploy`.

## macOS packaging

`packaging/macos/`:

* `Info.plist.in` - bundle id `com.murderbot1.voicecontroller`, `LSUIElement=1` (menu-bar/tray app, no Dock icon),
  `NSMicrophoneUsageDescription`, `NSAppleEventsUsageDescription`, `NSAccessibilityUsageDescription`,
  `LSMinimumSystemVersion=12.0`, `CFBundleShortVersionString=@VERSION@`.
* `entitlements.plist` - hardened-runtime entitlements: `com.apple.security.device.audio-input` (microphone) and
  `com.apple.security.cs.disable-library-validation` (the sherpa-onnx runtime pack is dlopen'd from the data dir).
  Not sandboxed.
* `make_app.sh` - creates `VoiceController.app`, builds `AppIcon.icns` from `packaging/icons/*.png` with `iconutil`,
  renders `Info.plist`, runs `macdeployqt`, signs, optionally notarizes, and writes
  `dist/VoiceController-macos-<arch>.zip` (`ditto`) and `dist/VoiceController-macos-<arch>.dmg`
  (`create-dmg` if installed, else `hdiutil`).

Local run on a Mac with Homebrew Qt:

```sh
brew install qt@6
export PATH="$(brew --prefix qt@6)/bin:$PATH"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_VERSION=0.0.0 -DVC_BUILD_QT=ON \
      -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
cmake --build build --parallel --target voicecontroller voicecontroller_cli
packaging/macos/make_app.sh --build-dir build --arch "$(uname -m)" --version 0.0.0 --out-dir dist
QT_QPA_PLATFORM=offscreen build/VoiceController.app/Contents/MacOS/voicecontroller --version
```

Without secrets the app is ad-hoc signed (`codesign --force --deep --sign -`) and not notarized: it runs locally
but Gatekeeper will warn on machines that download it. The workflow works unchanged without any secrets.

### Signing and notarization secrets (optional, all in GitHub repo Settings -> Secrets -> Actions)

| Secret | Meaning |
|---|---|
| `MACOS_CERTIFICATE_P12` | base64 of the exported "Developer ID Application" `.p12` certificate + private key |
| `MACOS_CERTIFICATE_PASSWORD` | password chosen when exporting the `.p12` |
| `MACOS_SIGNING_IDENTITY` | exact codesign identity, e.g. `Developer ID Application: Your Name (TEAMID)` (`security find-identity -v -p codesigning` shows it) |
| `MACOS_KEYCHAIN_PASSWORD` | optional password for the temporary CI keychain (random if empty) |
| `MACOS_NOTARIZATION_APPLE_ID` | Apple ID used with `xcrun notarytool` |
| `MACOS_NOTARIZATION_TEAM_ID` | Apple Developer Team ID |
| `MACOS_NOTARIZATION_PASSWORD` | app-specific password for that Apple ID (appleid.apple.com) |

Export the certificate once from Keychain Access (right-click the Developer ID Application certificate -> Export,
`.p12`), then base64-encode it: `base64 -i cert.p12` (macOS) or `certutil -encode cert.p12 cert.b64` (Windows,
strip the header/footer lines). When `MACOS_CERTIFICATE_P12` is set, the workflow imports it into a temporary
keychain and removes the keychain afterwards. When `MACOS_SIGNING_IDENTITY` is set, `make_app.sh` signs with the
hardened runtime and `entitlements.plist`; when the `MACOS_NOTARIZATION_*` secrets are also present it submits to
`notarytool --wait` and staples the ticket. Without `MACOS_SIGNING_IDENTITY`, the app is ad-hoc signed even if
other secrets are present.

## Linux packaging

`packaging/linux/`:

* `VoiceController.desktop` - launcher entry (`Exec=voicecontroller`, `Icon=voicecontroller`, `AudioVideo;Utility;`).
* `AppRun` - AppImage entry point: sets `LD_LIBRARY_PATH`, `QT_PLUGIN_PATH` (`usr/plugins` and
  `usr/lib/qt6/plugins`), `XDG_DATA_DIRS`, then execs `usr/bin/voicecontroller "$@"`.
* `make_appimage.sh` - stages `build/appimage-<arch>/VoiceController.AppDir` (`usr/bin/voicecontroller`, optional
  `voicecontroller_cli`, desktop file, hicolor icons 16..512, udev rule), downloads `linuxdeploy`,
  `linuxdeploy-plugin-qt` and `appimagetool` (arch-matched, pinned to the `continuous` release channel) into
  `build/appimage-tools`, runs `linuxdeploy --plugin qt`, installs our `AppRun`, builds
  `dist/VoiceController-linux-<arch>.AppImage` with `appimagetool --no-appstream`, and tars the same AppDir to
  `dist/VoiceController-linux-<arch>.tar.gz`.
* `99-voicecontroller.rules` - optional udev rule for the evdev hotkey fallback (A08): `TAG+="uaccess"` on
  `/dev/input/event*`. Install with
  `sudo cp 99-voicecontroller.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=input`,
  then re-login. (Users can alternatively be added to the `input` group.)

Local run on Linux (Ubuntu 22.04 or similar):

```sh
sudo apt-get install -y build-essential cmake pkg-config libcurl4-openssl-dev \
  qt6-base-dev qt6-base-dev-tools qt6-qpa-plugins libgl1-mesa-dev libegl1-mesa-dev \
  libxkbcommon-dev libxkbcommon-x11-0 libdbus-1-dev patchelf desktop-file-utils \
  xvfb xauth libxtst-dev libxtst6 libx11-dev libxi-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_VERSION=0.0.0 -DVC_BUILD_QT=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
packaging/linux/make_appimage.sh --build-dir build --arch "$(uname -m)" --version 0.0.0 --out-dir dist
APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=offscreen dist/VoiceController-linux-x86_64.AppImage --version
```

Builds on `ubuntu-22.04` (glibc 2.35) so the AppImage runs on distributions with glibc >= 2.35. The aarch64 job
uses GitHub's `ubuntu-22.04-arm` runner and the aarch64 builds of linuxdeploy/plugin-qt/appimagetool.

Icons: `packaging/icons/voicecontroller-{16,32,48,64,128,256,512,1024}.png` plus `voicecontroller.svg`, generated
by the stdlib-only `packaging/icons/make_icons.py` (re-run it to regenerate). macOS converts the PNGs to `AppIcon`
with `iconutil` inside `make_app.sh`.

## Smoke tests performed in CI

* CLI: `voicecontroller_cli --version`.
* Qt binary: `QT_QPA_PLATFORM=offscreen build/voicecontroller --version` (when the target exists).
* Packaged artifact: macOS bundle `VoiceController.app/Contents/MacOS/voicecontroller --version`; Linux AppImage
  `dist/VoiceController-linux-<arch>.AppImage --version` with `APPIMAGE_EXTRACT_AND_RUN=1`.
* `ctest` (portable tests + any `tests/unix` tests; A08's X11 test has `xvfb`, `xauth`, `libxtst*` available).

## Known limitations / notes for the orchestrator

* **Qt version on Ubuntu 22.04:** `qt6-base-dev` on jammy is Qt 6.2.4, while A09's README mentions Qt 6.5+. If
  A09 uses 6.5+ APIs, switch the Linux jobs to `jurplel/install-qt-action` (Qt 6.5.3+) or a newer distro/PPA;
  `unix-app.yml` and `release.yml` both have the single package-install step to change.
* **macOS x86_64 runner:** `macos-15-intel` is GitHub's last Intel image (supported until ~August 2027 per
  GitHub). After that, build x86_64 by cross-compiling with universal Qt or drop Intel support.
* **Codesigning/notarization is untested here:** the workflow paths are wired behind optional secrets and were
  validated only by reading/YAML checks, not with a real Developer ID certificate.
* **GUI/audio/hotkey behaviour** is not exercised by CI: the smoke tests only start the app offscreen and print
  the version. Manual QA is required on real desktops.
* The AppImage does not bundle the sherpa-onnx runtime pack or models; they are downloaded on demand by the app
  into the per-user data directory (A06/A14 design).
* `cmake/modules/packaging.cmake`'s install rules assume `voicecontroller_cli` exists; they are guarded by
  `if(TARGET ...)`.

## Manual QA checklist (human, on real hardware)

1. Download `VoiceController-macos-arm64.zip` (or x86_64), unzip, move `VoiceController.app` to `/Applications`.
   If not notarized: right-click -> Open once. Confirm it appears in the menu bar with no Dock icon.
2. Grant Microphone, Accessibility and Input Monitoring when prompted; verify the prompt texts from `Info.plist`.
3. Linux: `chmod +x VoiceController-linux-x86_64.AppImage && ./VoiceController-linux-x86_64.AppImage`. Confirm the
   tray icon appears, the HUD opens, and `--version` prints `0.1.<run>` for release builds.
4. Wayland without `input` group membership: verify the permission message mentions the `udev` rule and the
   `input` group; install `99-voicecontroller.rules` (or add the group) and re-test.
5. Verify auto-update (A14) from release N to N+1 using the published assets and `SHA256SUMS`.
6. macOS Gatekeeper: `spctl --assess --type execute -vv /Applications/VoiceController.app` (passes only when
   Developer ID signed + notarized).
