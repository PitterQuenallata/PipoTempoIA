# Dependencias de terceros

Se descargan con FetchContent, fijadas a commit. Las bibliotecas del núcleo y la línea de órdenes (tabla
siguiente) son de licencias permisivas. La aplicación y los plugins usan además JUCE, que no lo es (ver abajo).

| Biblioteca | Versión / commit | Licencia | Uso |
|---|---|---|---|
| [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) | 1.4.0 (`a670068d`) | MIT, © Signalsmith Audio | estiramiento temporal |
| [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) | 0.6.6 (`7bb1c8f3`) | MIT, © Signalsmith Audio | FFT/STFT de Stretch |
| [dr_wav (dr_libs)](https://github.com/mackron/dr_libs) | wav-0.14.6 (`35b5c392`) | Dominio público (Unlicense) o MIT-0, a elegir | lectura y escritura WAV |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) | 1.23.2, binarios oficiales (SHA256 en `cmake/OnnxRuntime.cmake`) | MIT, © Microsoft. Incluye componentes de terceros: ver su `ThirdPartyNotices.txt` | inferencia |
| [Beat This!](https://github.com/CPJKU/beat_this) | modelo `final0` | MIT, © 2024 Institute of Computational Perception, JKU Linz | red de beats y compases |
| [beat_this_cpp](https://github.com/mosynthkey/beat_this_cpp) | `07ab790a` | MIT, © 2025 Masaki Ono / Melissa Audio | exportación ONNX del modelo (SHA256 `c5c1466e…`) y referencia para `OnnxBeatModel.cpp` |

## Letra (aplicación y plugins, `PIPO_WITH_WHISPER=ON`)

| Componente | Versión fijada | Licencia | Cómo se usa |
|---|---|---|---|
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp), con ggml | 1.9.6 (`96ec4d98…`, SHA256 del archivo en `cmake/whisper/CMakeLists.txt`) | MIT, © The ggml authors | enlazado de forma estática, símbolos ocultos; en macOS los shaders Metal van dentro del binario |
| Pesos [Whisper large-v3-turbo](https://huggingface.co/openai/whisper-large-v3-turbo) en GGML, cuantizados `q5_0` | repositorio [ggerganov/whisper.cpp](https://huggingface.co/ggerganov/whisper.cpp), revisión `5359861c…`; 574 041 195 bytes; SHA256 `39422170…` | MIT: OpenAI publica código y pesos de Whisper bajo MIT (README de [openai/whisper](https://github.com/openai/whisper)); las fichas de ambos repositorios declaran `license: mit` | **no se distribuye**: lo descarga la persona usuaria al pulsar el botón, o elige un archivo que ya tenga |

No se incluye separación de voz. Se probó HTDemucs solo para evaluar: el código de Demucs es MIT, pero su autor
indicó que **los pesos no están cubiertos por esa licencia** y se ofrecen solo para investigación
(facebookresearch/demucs, issues #327 y #384), así que no se deben incorporar a la aplicación.

## Código propio reutilizado de PipoEdit

El análisis de tono y acordes (`core/src/Harmony.cpp`, `core/include/pipo/Harmony.h`), sus casos de prueba
(`tests/test_music.cpp`), los nombres de acordes y las digitaciones de guitarra (`app/src/Naming.h`) y el diseño de
los diagramas de `app/src/Panel.cpp` están portados de **PipoEdit** (`core/src/harmony.cpp`,
`core/tests/test_harmony.cpp`, `macos/Sources/PipoUI/Harmony.swift` y `HarmonyView.swift`).

PipoEdit y pipoTempoIA son del mismo autor y comparten licencia (ver `LICENSE.md`).
El remuestreo de `Harmony.cpp` es propio de este proyecto (no se usa el motor de PipoEdit).

`core/src/OnnxBeatModel.cpp` está reescrito siguiendo beat_this y beat_this_cpp; no se incluyen sus otras
dependencias (PocketFFT, r8brain, miniaudio). La licencia MIT de Beat This! es la de su repositorio;
los datos con los que se entrenó el modelo tienen sus propios derechos y no se distribuyen.

En macOS se enlaza además el framework Accelerate del sistema (opción `PIPO_USE_ACCELERATE`).
Al distribuir binarios hay que incluir los avisos MIT de todo lo anterior y `ThirdPartyNotices.txt`.

## Aplicación y plugins (`PIPO_BUILD_APP=ON`)

**JUCE 8.0.18-security** (`e929d107f59a7d14d826236bbe66fcc4ee46fdc8`), https://github.com/juce-framework/JUCE.
Sus módulos tienen licencia doble: AGPLv3 o comercial. Esta aplicación se distribuye con la licencia comercial
JUCE 8, nivel *Starter* (https://juce.com/legal/juce-8-licence/). Quien compile o distribuya su propia versión
debe cumplir por su cuenta una de las dos licencias de JUCE.

Componentes incluidos en los módulos de JUCE que se compilan (lista completa en su `LICENSE.md`):

| Componente | Licencia |
|---|---|
| VST3 SDK (© Steinberg) | MIT. «VST» es marca registrada de Steinberg |
| AudioUnitSDK (© Apple) | Apache 2.0 |
| FLAC | BSD |
| zlib, pnglib | zlib |
| jpeglib | Independent JPEG Group («this software is based in part on the work of the Independent JPEG Group») |
| HarfBuzz | Old MIT |
| SheenBidi | Apache 2.0 |

ASIO, AAX, Ogg Vorbis, navegador web y cURL están desactivados o no se usan. No se distribuye ninguna fuente
tipográfica: se usa la del sistema.
