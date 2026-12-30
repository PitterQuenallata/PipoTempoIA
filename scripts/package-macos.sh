#!/bin/bash
# Crea el instalador de Mac (un DMG con un PKG dentro) en dist/macos/.
# Uso: scripts/package-macos.sh [carpeta]. La carpeta puede ser la de compilacion (por defecto build-app) o una
# que ya reuna pipoTempoIA.app, .vst3, .component y Licencias.
# Con certificados de Apple: PIPO_PKG_SIGN="Developer ID Installer: ..." firma el PKG (falta notarizar aparte).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$(cd "${1:-$ROOT/build-app}" && pwd)"
VERSION="$(sed -nE 's/^project\(pipoTempoIA VERSION ([0-9.]+).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="pipoTempoIA-$VERSION-macos-arm64"
OUT="$ROOT/dist/macos/$NAME.dmg"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/pkg" "$STAGE/dmg/Licencias" "$ROOT/dist/macos"

if [ -d "$SRC/pipoTempoIA.app" ]; then
  APP="$SRC/pipoTempoIA.app" VST3="$SRC/pipoTempoIA.vst3" AU="$SRC/pipoTempoIA.component"
  cp "$SRC"/Licencias/* "$STAGE/dmg/Licencias/"
else
  ART="$SRC/app/PipoTempoIA_artefacts/Release"
  APP="$ART/Standalone/pipoTempoIA.app" VST3="$ART/VST3/pipoTempoIA.vst3" AU="$ART/AU/pipoTempoIA.component"
  # Avisos de licencia: los mismos que reune scripts/build-windows.sh.
  cp "$ROOT/LICENSE.md" "$ROOT/THIRD_PARTY.md" "$ROOT"/licenses/*.txt "$STAGE/dmg/Licencias/"
  aviso() { # DEPENDENCIA archivo destino
    local dir
    dir="$(sed -nE "s/^FETCHCONTENT_SOURCE_DIR_$1:[A-Z]+=(.*)/\1/p" "$SRC/CMakeCache.txt")"
    cp "${dir:-$SRC/_deps/$(echo "$1" | tr '[:upper:]' '[:lower:]')-src}/$2" "$STAGE/dmg/Licencias/$3"
  }
  aviso ONNXRUNTIME_BIN LICENSE onnxruntime-LICENSE.txt
  aviso ONNXRUNTIME_BIN ThirdPartyNotices.txt onnxruntime-ThirdPartyNotices.txt
  aviso JUCE LICENSE.md JUCE-LICENSE.md
  aviso WHISPER LICENSE whisper.cpp-ggml-LICENSE.txt
  aviso SIGNALSMITH_STRETCH LICENSE.txt signalsmith-stretch-LICENSE.txt
  aviso SIGNALSMITH_LINEAR LICENSE.txt signalsmith-linear-LICENSE.txt
  aviso DR_LIBS LICENSE dr_libs-LICENSE.txt
fi

componente() { # id paquete destino
  local root="$STAGE/root-$1" plist="$STAGE/$1.plist"
  mkdir "$root"
  ditto --norsrc --noextattr "$2" "$root/$(basename "$2")"
  codesign --verify --deep --strict "$root/$(basename "$2")"
  # Sin esto, el instalador podria actualizar una copia que encuentre en otra carpeta en vez de usar el destino.
  pkgbuild --quiet --analyze --root "$root" "$plist"
  plutil -replace 0.BundleIsRelocatable -bool NO "$plist"
  pkgbuild --quiet --root "$root" --component-plist "$plist" --install-location "$3" \
    --identifier "com.blakor.pipotempoia.pkg.$1" --version "$VERSION" "$STAGE/pkg/$1.pkg"
}
# Los tres a la vez: comprimir el modelo es lo que mas tarda.
pids=()
componente app "$APP" /Applications & pids+=($!)
componente au "$AU" /Library/Audio/Plug-Ins/Components & pids+=($!)
componente vst3 "$VST3" /Library/Audio/Plug-Ins/VST3 & pids+=($!)
for pid in "${pids[@]}"; do wait "$pid"; done

sed "s/@VERSION@/$VERSION/g" "$ROOT/installer/macos/distribution.xml" > "$STAGE/distribution.xml"
firma=()
if [ -n "${PIPO_PKG_SIGN:-}" ]; then firma=(--sign "$PIPO_PKG_SIGN"); fi
productbuild --quiet --distribution "$STAGE/distribution.xml" --package-path "$STAGE/pkg" \
  ${firma[@]+"${firma[@]}"} "$STAGE/dmg/Instalar pipoTempoIA.pkg"

cp "$ROOT/installer/macos/LEEME.txt" "$STAGE/dmg/LEEME.txt"
rm -f "$OUT"
hdiutil create -quiet -volname "pipoTempoIA $VERSION" -srcfolder "$STAGE/dmg" -fs HFS+ -format UDZO "$OUT"
ls -l "$OUT"
