# App independiente y plugins (AU, VST3) con JUCE 8. Se activa con -DPIPO_BUILD_APP=ON.
include(FetchContent)
FetchContent_Declare(juce
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG e929d107f59a7d14d826236bbe66fcc4ee46fdc8) # 8.0.18-security
FetchContent_MakeAvailable(juce)

set_target_properties(pipo_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

option(PIPO_WITH_WHISPER "Sacar la letra (whisper.cpp; el modelo se descarga aparte)" ON)
if(PIPO_WITH_WHISPER)
  add_subdirectory("${PROJECT_SOURCE_DIR}/cmake/whisper" whisper)
endif()

set(PIPO_FORMATS Standalone VST3)
if(APPLE)
  list(APPEND PIPO_FORMATS AU)
endif()

# moduleinfo.json se genera ejecutando el plugin: imposible al compilar para otro sistema.
set(PIPO_VST3_MANIFEST TRUE)
if(CMAKE_CROSSCOMPILING)
  set(PIPO_VST3_MANIFEST FALSE)
endif()

juce_add_plugin(PipoTempoIA
  PRODUCT_NAME "pipoTempoIA"
  COMPANY_NAME "Blakor"
  BUNDLE_ID com.blakor.pipotempoia
  PLUGIN_MANUFACTURER_CODE Blkr
  PLUGIN_CODE Ptia
  FORMATS ${PIPO_FORMATS}
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  AU_MAIN_TYPE kAudioUnitType_Effect
  VST3_CATEGORIES Fx Tools
  DESCRIPTION "Lleva una canción a un tempo fijo"
  VST3_AUTO_MANIFEST ${PIPO_VST3_MANIFEST}
  COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(PipoTempoIA PRIVATE
  src/BarEdit.cpp
  src/Controller.cpp
  src/Overlays.cpp
    src/ViewsArrange.cpp
  src/Review.cpp
  src/Tempo.cpp
  src/Edits.cpp
  src/Export.cpp
  src/Lyrics.cpp
  src/LyricsJobs.cpp
  src/LyricsPanel.cpp
  src/ModelStore.cpp
  src/Panel.cpp
  src/Transcriber.cpp
  src/PreviewPlayer.cpp
  src/PluginProcessor.cpp
  src/PluginEditor.cpp
  src/Views.cpp)
target_include_directories(PipoTempoIA PUBLIC src)

target_compile_definitions(PipoTempoIA PUBLIC
  JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_OGGVORBIS=0
  JUCE_USE_WINDOWS_MEDIA_FORMAT=0
  JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(PipoTempoIA
  PRIVATE
    pipo_core
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_cryptography
  PUBLIC
    juce::juce_recommended_config_flags)

if(PIPO_WITH_WHISPER)
  target_compile_definitions(PipoTempoIA PUBLIC PIPO_WITH_WHISPER)
  target_link_libraries(PipoTempoIA PRIVATE whisper)
  if(APPLE)
    # La visibilidad oculta no llega a los simbolos de la biblioteca Metal embebida (ensamblador).
    target_link_options(PipoTempoIA PUBLIC "LINKER:-unexported_symbol,_ggml_*")
  endif()
endif()

if(MSVC)
  target_compile_options(PipoTempoIA PUBLIC /utf-8 /bigobj)
else()
  # Sin rutas de este ordenador dentro de los binarios (__FILE__).
  target_compile_options(PipoTempoIA PRIVATE -Wall -Wextra)
  target_compile_options(PipoTempoIA PUBLIC "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
  target_compile_options(pipo_core PRIVATE "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
endif()

target_sources(PipoTempoIA_Standalone PRIVATE src/StandaloneApp.cpp)

# Cada paquete lleva dentro la biblioteca de ONNX Runtime y el modelo: nada depende de rutas de compilacion.
function(pipo_bundle_onnx target)
  if(APPLE)
    set(contents "$<TARGET_BUNDLE_CONTENT_DIR:${target}>")
    set_target_properties(${target} PROPERTIES
      INSTALL_RPATH "@loader_path/../Frameworks"
      BUILD_WITH_INSTALL_RPATH ON)
    # Antes de enlazar: JUCE carga el VST3 recien creado para generar moduleinfo.json.
    add_custom_command(TARGET ${target} PRE_LINK
      COMMAND ${CMAKE_COMMAND} -E make_directory "${contents}/Frameworks" "${contents}/Resources"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PIPO_ONNX_RUNTIME_FILE}" "${contents}/Frameworks"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PIPO_MODEL_FILE}" "${contents}/Resources/beat_this.onnx"
      VERBATIM)
  elseif(WIN32)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/app/src/OrtDelayLoad.cpp")
    target_link_options(${target} PRIVATE /DELAYLOAD:onnxruntime.dll)
    target_link_libraries(${target} PRIVATE delayimp)
    add_custom_command(TARGET ${target} PRE_LINK
      COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PIPO_ONNX_RUNTIME_FILE}" "${PIPO_MODEL_FILE}" "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
  endif()
endfunction()

# Firma local (ad hoc) del paquete completo, despues de todo lo demas.
function(pipo_sign target)
  if(APPLE)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND codesign --force --sign - "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Frameworks/$<PATH:GET_FILENAME,${PIPO_ONNX_RUNTIME_FILE}>"
      COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:${target}>"
      VERBATIM)
  endif()
endfunction()

foreach(format ${PIPO_FORMATS})
  if(PIPO_WITH_ONNX)
    pipo_bundle_onnx(PipoTempoIA_${format})
  endif()
  if(PIPO_WITH_ONNX)
    pipo_sign(PipoTempoIA_${format})
  endif()
endforeach()

if(PIPO_BUILD_TESTS)
  add_subdirectory(tests)
endif()
