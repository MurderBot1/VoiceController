#!/usr/bin/env bash
# Build VoiceController.app from the built Qt app binary, deploy Qt, sign, (optionally) notarize and zip/dmg it.
#
# Usage:
#   packaging/macos/make_app.sh --build-dir build --arch arm64 --version 0.1.42 [--out-dir dist]
#
# Contract with cmake/modules/qt.cmake (A09): target `voicecontroller`, executable at <build-dir>/voicecontroller.
# Output:
#   <build-dir>/VoiceController.app
#   <out-dir>/VoiceController-macos-<arch>.zip   (asset name is a contract with A14)
#   <out-dir>/VoiceController-macos-<arch>.dmg   (best effort; create-dmg if installed, else hdiutil)
#
# Signing / notarization are opt-in via environment variables (see docs/PACKAGING.md):
#   MACOS_SIGNING_IDENTITY        "Developer ID Application: Name (TEAMID)"; empty => ad-hoc `codesign -s -`
#   MACOS_NOTARIZATION_APPLE_ID   Apple ID for notarytool
#   MACOS_NOTARIZATION_TEAM_ID    Apple Developer Team ID
#   MACOS_NOTARIZATION_PASSWORD   app-specific password for that Apple ID
set -euo pipefail

BUILD_DIR="build"
ARCH="$(uname -m)"
VERSION="0.0.0"
OUT_DIR="dist"
APP_NAME="VoiceController"
BUNDLE_ID="com.murderbot1.voicecontroller"
MIN_MACOS="12.0"

usage() {
  sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --arch) ARCH="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    --app-name) APP_NAME="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

case "$ARCH" in
  arm64|x86_64) ;;
  aarch64) ARCH="arm64" ;;
  *) echo "unsupported macOS arch: $ARCH" >&2; exit 2 ;;
esac

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
BIN="$BUILD_DIR/voicecontroller"
if [ ! -f "$BIN" ]; then
  echo "error: missing $BIN (was the voicecontroller target built?)" >&2
  exit 1
fi
chmod +x "$BIN"

APP="$BUILD_DIR/${APP_NAME}.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$APP/Contents/Frameworks"

cp "$BIN" "$APP/Contents/MacOS/voicecontroller"
chmod +x "$APP/Contents/MacOS/voicecontroller"

# App icon: build AppIcon.icns from the checked-in PNG set on macOS (iconutil is always present there).
if command -v iconutil >/dev/null 2>&1; then
  ICONSET_DIR="$(mktemp -d)"
  ICONSET="$ICONSET_DIR/AppIcon.iconset"
  mkdir -p "$ICONSET"
  ICON_SRC="$ROOT_DIR/packaging/icons"
  cp "$ICON_SRC/voicecontroller-16.png"   "$ICONSET/icon_16x16.png"
  cp "$ICON_SRC/voicecontroller-32.png"   "$ICONSET/icon_16x16@2x.png"
  cp "$ICON_SRC/voicecontroller-32.png"   "$ICONSET/icon_32x32.png"
  cp "$ICON_SRC/voicecontroller-64.png"   "$ICONSET/icon_32x32@2x.png"
  cp "$ICON_SRC/voicecontroller-128.png"  "$ICONSET/icon_128x128.png"
  cp "$ICON_SRC/voicecontroller-256.png"  "$ICONSET/icon_128x128@2x.png"
  cp "$ICON_SRC/voicecontroller-256.png"  "$ICONSET/icon_256x256.png"
  cp "$ICON_SRC/voicecontroller-512.png"  "$ICONSET/icon_256x256@2x.png"
  cp "$ICON_SRC/voicecontroller-512.png"  "$ICONSET/icon_512x512.png"
  cp "$ICON_SRC/voicecontroller-1024.png" "$ICONSET/icon_512x512@2x.png"
  iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"
  rm -rf "$ICONSET_DIR"
else
  echo "warning: iconutil not found; bundle built without an .icns icon" >&2
fi

# Info.plist from the template (version plumbing: CFBundleShortVersionString/CFBundleVersion = VC_VERSION).
sed -e "s/@VERSION@/${VERSION}/g" \
    -e "s/@EXECUTABLE@/voicecontroller/g" \
    -e "s/@BUNDLE_ID@/${BUNDLE_ID}/g" \
    -e "s/@APP_NAME@/${APP_NAME}/g" \
    -e "s/@MIN_MACOS@/${MIN_MACOS}/g" \
    "$SCRIPT_DIR/Info.plist.in" > "$APP/Contents/Info.plist"
if command -v plutil >/dev/null 2>&1; then
  plutil -lint "$APP/Contents/Info.plist" >/dev/null
fi

# Bundle Qt frameworks and plugins. On CI, macdeployqt comes from Homebrew qt@6 on PATH.
if command -v macdeployqt >/dev/null 2>&1; then
  macdeployqt "$APP" -always-overwrite
else
  echo "warning: macdeployqt not found; $APP will depend on the Qt installation of this machine" >&2
fi

# Code signing: Developer ID + hardened runtime when an identity is provided, otherwise ad-hoc.
if [ -n "${MACOS_SIGNING_IDENTITY:-}" ]; then
  echo "Signing $APP with '$MACOS_SIGNING_IDENTITY' (hardened runtime)"
  codesign --force --deep --options runtime --timestamp \
    --entitlements "$SCRIPT_DIR/entitlements.plist" \
    --sign "$MACOS_SIGNING_IDENTITY" "$APP"
else
  echo "Ad-hoc signing $APP (MACOS_SIGNING_IDENTITY not set)"
  codesign --force --deep --sign - "$APP"
fi
codesign --verify --deep --strict "$APP"

# Notarization (only when both signing and notarization credentials are present).
if [ -n "${MACOS_SIGNING_IDENTITY:-}" ] && [ -n "${MACOS_NOTARIZATION_APPLE_ID:-}" ] \
   && [ -n "${MACOS_NOTARIZATION_TEAM_ID:-}" ] && [ -n "${MACOS_NOTARIZATION_PASSWORD:-}" ]; then
  echo "Submitting $APP for notarization"
  NOTARY_ZIP="$BUILD_DIR/notarize-${ARCH}.zip"
  rm -f "$NOTARY_ZIP"
  ditto -c -k --keepParent "$APP" "$NOTARY_ZIP"
  xcrun notarytool submit "$NOTARY_ZIP" \
    --apple-id "$MACOS_NOTARIZATION_APPLE_ID" \
    --team-id "$MACOS_NOTARIZATION_TEAM_ID" \
    --password "$MACOS_NOTARIZATION_PASSWORD" \
    --wait
  rm -f "$NOTARY_ZIP"
  xcrun stapler staple "$APP"
  xcrun stapler validate "$APP"
else
  echo "Skipping notarization (set MACOS_SIGNING_IDENTITY and MACOS_NOTARIZATION_* to enable)"
fi

mkdir -p "$OUT_DIR"

ZIP="$OUT_DIR/${APP_NAME}-macos-${ARCH}.zip"
rm -f "$ZIP"
ditto -c -k --keepParent "$APP" "$ZIP"
echo "Created $ZIP"

# DMG for drag-to-Applications installs. create-dmg is optional; hdiutil is the built-in fallback.
DMG="$OUT_DIR/${APP_NAME}-macos-${ARCH}.dmg"
rm -f "$DMG"
STAGE="$(mktemp -d)"
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
if command -v create-dmg >/dev/null 2>&1; then
  create-dmg \
    --volname "$APP_NAME" \
    --window-size 540 360 \
    --icon "${APP_NAME}.app" 140 170 \
    --app-drop-link 400 170 \
    --hide-extension "${APP_NAME}.app" \
    "$DMG" "$STAGE" || true
fi
if [ ! -f "$DMG" ]; then
  hdiutil create -volname "$APP_NAME" -srcfolder "$STAGE" -ov -format UDZO "$DMG" >/dev/null
fi
rm -rf "$STAGE"
echo "Created $DMG"
echo "App bundle: $APP"
