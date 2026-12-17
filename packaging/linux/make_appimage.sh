#!/usr/bin/env bash
# Package the built Qt app as an AppImage and a .tar.gz of the same AppDir tree.
#
# Usage:
#   packaging/linux/make_appimage.sh --build-dir build --arch x86_64 --version 0.1.42 [--out-dir dist]
#
# Contract with cmake/modules/qt.cmake (A09): target `voicecontroller`, executable at <build-dir>/voicecontroller.
# Output:
#   <out-dir>/VoiceController-linux-<arch>.AppImage   (asset name is a contract with A14; arch = x86_64|aarch64)
#   <out-dir>/VoiceController-linux-<arch>.tar.gz     (same AppDir tree)
#
# Tools (linuxdeploy, linuxdeploy-plugin-qt, appimagetool) are downloaded once into --tools-dir
# (default: <repo>/build/appimage-tools) if not already present. Set APPIMAGE_EXTRACT_AND_RUN is handled here
# so the tools also work on runners/containers without FUSE.
set -euo pipefail

BUILD_DIR="build"
ARCH="$(uname -m)"
VERSION="0.0.0"
OUT_DIR="dist"
TOOLS_DIR=""

usage() {
  sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --arch) ARCH="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    --tools-dir) TOOLS_DIR="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

case "$ARCH" in
  x86_64|amd64|x64) ARCH="x86_64" ;;
  aarch64|arm64) ARCH="aarch64" ;;
  *) echo "unsupported Linux arch: $ARCH" >&2; exit 2 ;;
esac

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
BIN="$BUILD_DIR/voicecontroller"
if [ ! -f "$BIN" ]; then
  echo "error: missing $BIN (was the voicecontroller target built?)" >&2
  exit 1
fi
chmod +x "$BIN"

if [ -z "$TOOLS_DIR" ]; then
  TOOLS_DIR="$ROOT_DIR/build/appimage-tools"
fi
mkdir -p "$TOOLS_DIR" "$OUT_DIR"

fetch_tool() {
  # fetch_tool <url> <dest>
  local url="$1" dest="$2"
  if [ ! -s "$dest" ]; then
    echo "Downloading $(basename "$dest") from $url"
    curl -fsSL --retry 3 --retry-delay 2 -o "$dest.part" "$url"
    mv "$dest.part" "$dest"
  fi
  chmod +x "$dest"
}

fetch_tool "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-${ARCH}.AppImage" \
  "$TOOLS_DIR/linuxdeploy"
fetch_tool "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-${ARCH}.AppImage" \
  "$TOOLS_DIR/linuxdeploy-plugin-qt"
fetch_tool "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${ARCH}.AppImage" \
  "$TOOLS_DIR/appimagetool"

WORK="$ROOT_DIR/build/appimage-${ARCH}"
APP_DIR="$WORK/VoiceController.AppDir"
rm -rf "$WORK"
mkdir -p "$APP_DIR/usr/bin" "$APP_DIR/usr/share/applications" "$APP_DIR/usr/share/voicecontroller"

cp "$BIN" "$APP_DIR/usr/bin/voicecontroller"
chmod +x "$APP_DIR/usr/bin/voicecontroller"
if [ -f "$BUILD_DIR/voicecontroller_cli" ]; then
  cp "$BUILD_DIR/voicecontroller_cli" "$APP_DIR/usr/bin/voicecontroller_cli"
  chmod +x "$APP_DIR/usr/bin/voicecontroller_cli"
fi

# Icons in the hicolor theme plus the root icon linuxdeploy/appimagetool expect.
for size in 16 32 48 64 128 256 512; do
  mkdir -p "$APP_DIR/usr/share/icons/hicolor/${size}x${size}/apps"
  cp "$ROOT_DIR/packaging/icons/voicecontroller-${size}.png" \
     "$APP_DIR/usr/share/icons/hicolor/${size}x${size}/apps/voicecontroller.png"
done
cp "$ROOT_DIR/packaging/icons/voicecontroller-256.png" "$APP_DIR/voicecontroller.png"

cp "$ROOT_DIR/packaging/linux/VoiceController.desktop" "$APP_DIR/usr/share/applications/voicecontroller.desktop"
cp "$ROOT_DIR/packaging/linux/VoiceController.desktop" "$APP_DIR/voicecontroller.desktop"
cp "$ROOT_DIR/packaging/linux/99-voicecontroller.rules" "$APP_DIR/usr/share/voicecontroller/99-voicecontroller.rules"

export PATH="$TOOLS_DIR:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1
export ARCH="$ARCH"

QMAKE_BIN="${QMAKE:-$(command -v qmake6 || command -v qmake || true)}"
if [ -z "$QMAKE_BIN" ]; then
  echo "error: qmake6/qmake not found on PATH (install Qt 6 dev packages, e.g. qt6-base-dev)" >&2
  exit 1
fi
export QMAKE="$QMAKE_BIN"
echo "Using qmake: $QMAKE"

# linuxdeploy bundles the app's non-system shared libraries; the qt plugin adds Qt libs and platform plugins.
"$TOOLS_DIR/linuxdeploy" \
  --appdir "$APP_DIR" \
  --executable "$APP_DIR/usr/bin/voicecontroller" \
  --desktop-file "$ROOT_DIR/packaging/linux/VoiceController.desktop" \
  --icon-file "$ROOT_DIR/packaging/icons/voicecontroller-256.png" \
  --plugin qt

# linuxdeploy may generate AppRun as a symlink into usr/bin; remove it first so cp never writes through the symlink
# (which would overwrite the real executable with this script), then install ours for the right env vars.
rm -f "$APP_DIR/AppRun"
cp "$ROOT_DIR/packaging/linux/AppRun" "$APP_DIR/AppRun"
chmod +x "$APP_DIR/AppRun"

APPIMAGE="$OUT_DIR/VoiceController-linux-${ARCH}.AppImage"
rm -f "$APPIMAGE"
"$TOOLS_DIR/appimagetool" --no-appstream "$APP_DIR" "$APPIMAGE"
chmod +x "$APPIMAGE"
echo "Created $APPIMAGE"

TARBALL="$OUT_DIR/VoiceController-linux-${ARCH}.tar.gz"
rm -f "$TARBALL"
tar -C "$APP_DIR" -czf "$TARBALL" .
echo "Created $TARBALL"
