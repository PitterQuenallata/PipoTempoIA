#!/bin/bash
# Reune la app y los plugins de Mac ya compilados en un zip, en dist/macos/.
# Uso: scripts/package-macos.sh [carpeta de compilacion]. Los avisos salen de scripts/build-windows.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ART="${1:-$ROOT/build-app}/app/PipoTempoIA_artefacts/Release"
VERSION="$(sed -nE 's/^project\(pipoTempoIA VERSION ([0-9.]+).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="pipoTempoIA-$VERSION-macos-arm64"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/$NAME" "$ROOT/dist/macos"
for item in Standalone/pipoTempoIA.app VST3/pipoTempoIA.vst3 AU/pipoTempoIA.component; do
  ditto "$ART/$item" "$STAGE/$NAME/$(basename "$item")"
  codesign --verify --deep --strict "$STAGE/$NAME/$(basename "$item")"
done
cp -R "$ROOT/build-win/stage/pipoTempoIA-$VERSION-win-x64/Licencias" "$STAGE/$NAME/Licencias"
cp "$ROOT/installer/macos/LEEME.txt" "$STAGE/$NAME/LEEME.txt"
rm -f "$ROOT/dist/macos/$NAME.zip"
ditto -c -k --norsrc --noextattr --keepParent "$STAGE/$NAME" "$ROOT/dist/macos/$NAME.zip"
