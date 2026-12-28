#!/bin/bash
# Compila pipoTempoIA para Windows x64 desde macOS y deja el instalador y el zip en dist/windows/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build-win"
DIST="$ROOT/dist/windows"
VERSION="$(sed -nE 's/^project\(pipoTempoIA VERSION ([0-9.]+).*/\1/p' "$ROOT/CMakeLists.txt")"
JOBS="${JOBS:-6}"

args=(-S "$ROOT" -B "$BUILD" -G "Unix Makefiles"
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchains/windows-x64-clang-cl.cmake"
  -DCMAKE_BUILD_TYPE=Release -DPIPO_BUILD_APP=ON -DPIPO_WITH_WHISPER=ON
  -DGGML_AVX512=OFF -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_BMI2=ON)
# Se aprovecha lo ya descargado por las compilaciones de Mac.
for pair in JUCE:juce DR_LIBS:dr_libs SIGNALSMITH_LINEAR:signalsmith_linear \
            SIGNALSMITH_STRETCH:signalsmith_stretch WHISPER:whisper; do
  src="$ROOT/build-app/_deps/${pair#*:}-src"
  if [ -d "$src" ]; then args+=("-DFETCHCONTENT_SOURCE_DIR_${pair%:*}=$src"); fi
done
for model in "$ROOT/build-fase7/beat_this.onnx" "$ROOT/build-app/beat_this.onnx"; do
  if [ -f "$model" ]; then args+=("-DPIPO_MODEL_FILE=$model"); break; fi
done

cmake "${args[@]}"
cmake --build "$BUILD" -j"$JOBS"

# Lo que se reparte, reunido desde cero.
ART="$BUILD/app/PipoTempoIA_artefacts/Release"
STAGE="$BUILD/stage"
rm -rf "$STAGE"
APP="$STAGE/pipoTempoIA-$VERSION-win-x64"
mkdir -p "$APP/Standalone" "$APP/VST3" "$APP/Licencias" "$DIST"
cp "$ART/Standalone/pipoTempoIA.exe" "$ART/Standalone/onnxruntime.dll" "$APP/Standalone/"
cp "$ART/Standalone/beat_this.onnx" "$APP/Standalone/"
# Del VST3 solo el plugin, la biblioteca y el modelo (nada de .lib ni .exp del enlazador).
BIN="pipoTempoIA.vst3/Contents/x86_64-win"
mkdir -p "$APP/VST3/$BIN"
cp "$ART/VST3/$BIN/pipoTempoIA.vst3" "$ART/VST3/$BIN/onnxruntime.dll" "$ART/VST3/$BIN/beat_this.onnx" "$APP/VST3/$BIN/"

# Avisos de licencia: THIRD_PARTY.md y los textos completos de lo que va dentro.
cp "$ROOT/LICENSE.md" "$ROOT/THIRD_PARTY.md" "$ROOT"/licenses/*.txt "$APP/Licencias/"
cache() { sed -nE "s/^$1:[A-Z]+=(.*)/\1/p" "$BUILD/CMakeCache.txt"; }
dep() { local v; v="$(cache "FETCHCONTENT_SOURCE_DIR_$1")"; echo "${v:-$BUILD/_deps/$2-src}"; }
ORT="$(dep ONNXRUNTIME_BIN onnxruntime_bin)"
JUCE="$(dep JUCE juce)"
cp "$ORT/LICENSE" "$APP/Licencias/onnxruntime-LICENSE.txt"
cp "$ORT/ThirdPartyNotices.txt" "$APP/Licencias/onnxruntime-ThirdPartyNotices.txt"
cp "$JUCE/LICENSE.md" "$APP/Licencias/JUCE-LICENSE.md"
cp "$(dep WHISPER whisper)/LICENSE" "$APP/Licencias/whisper.cpp-ggml-LICENSE.txt"
cp "$(dep SIGNALSMITH_STRETCH signalsmith_stretch)/LICENSE.txt" "$APP/Licencias/signalsmith-stretch-LICENSE.txt"
cp "$(dep SIGNALSMITH_LINEAR signalsmith_linear)/LICENSE.txt" "$APP/Licencias/signalsmith-linear-LICENSE.txt"
cp "$(dep DR_LIBS dr_libs)/LICENSE" "$APP/Licencias/dr_libs-LICENSE.txt"

# Texto para Windows: fin de linea CRLF y marca UTF-8.
{ printf '\xEF\xBB\xBF'; sed 's/$/\r/' "$ROOT/installer/windows/LEEME.txt"; } > "$APP/LEEME.txt"

ZIP="$DIST/pipoTempoIA-$VERSION-win-x64-portable.zip"
rm -f "$ZIP"
(cd "$STAGE" && zip -qr -X "$ZIP" "$(basename "$APP")")

# La lista del desinstalador sale de lo que se instala: se borra eso y nada mas.
list="$STAGE/desinstalar.nsh"
vst="$STAGE/desinstalar-vst3.nsh"
: > "$list"
: > "$vst"
emit() { # carpeta_de_origen destino_en_nsis lista
  (cd "$1" && find . -type f | sed 's|^\./||' | sort) | while read -r f; do
    printf 'Delete "%s\\%s"\n' "$2" "${f//\//\\}"
  done >> "$3"
  (cd "$1" && find . -mindepth 1 -type d | sed 's|^\./||' | sort -r) | while read -r d; do
    printf 'RMDir "%s\\%s"\n' "$2" "${d//\//\\}"
  done >> "$3"
  printf 'RMDir "%s"\n' "$2" >> "$3"
}
emit "$APP/VST3/pipoTempoIA.vst3" '$COMMONFILES64\VST3\pipoTempoIA.vst3' "$vst"
emit "$APP/Licencias" '$INSTDIR\Licencias' "$list"
emit "$APP/Standalone" '$INSTDIR' "$list"

SETUP="$DIST/pipoTempoIA-Setup-$VERSION-x64.exe"
makensis -V2 -INPUTCHARSET UTF8 "-DVERSION=$VERSION" "-DSTAGE=$APP" "-DLISTA=$list" "-DLISTA_VST=$vst" "-DSALIDA=$SETUP" \
  "$ROOT/installer/windows/pipoTempoIA.nsi"
ls -l "$SETUP" "$ZIP"
