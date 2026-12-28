# ONNX Runtime (MIT), binarios oficiales, y el modelo Beat This! convertido a ONNX.
# Todo con version y SHA256 fijos. Solo se desempaquetan; no se ejecuta nada de ellos.
include(FetchContent)

set(_ort_version 1.23.2)
if(APPLE)
  if(CMAKE_OSX_ARCHITECTURES)
    set(_arch "${CMAKE_OSX_ARCHITECTURES}")
  else()
    set(_arch "${CMAKE_SYSTEM_PROCESSOR}")
  endif()
  if(_arch STREQUAL "arm64")
    set(_ort_pkg osx-arm64-${_ort_version}.tgz)
    set(_ort_sha b4d513ab2b26f088c66891dbbc1408166708773d7cc4163de7bdca0e9bbb7856)
  elseif(_arch STREQUAL "x86_64")
    set(_ort_pkg osx-x86_64-${_ort_version}.tgz)
    set(_ort_sha d10359e16347b57d9959f7e80a225a5b4a66ed7d7e007274a15cae86836485a6)
  else()
    set(_ort_pkg osx-universal2-${_ort_version}.tgz)
    set(_ort_sha 49ae8e3a66ccb18d98ad3fe7f5906b6d7887df8a5edd40f49eb2b14e20885809)
  endif()
elseif(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_ort_pkg win-x64-${_ort_version}.zip)
  set(_ort_sha 0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  set(_ort_pkg linux-x64-${_ort_version}.tgz)
  set(_ort_sha 1fa4dcaef22f6f7d5cd81b28c2800414350c10116f5fdd46a2160082551c5f9b)
else()
  message(FATAL_ERROR "Sin binarios de ONNX Runtime para esta plataforma; usa -DPIPO_WITH_ONNX=OFF")
endif()

FetchContent_Declare(onnxruntime_bin
  URL https://github.com/microsoft/onnxruntime/releases/download/v${_ort_version}/onnxruntime-${_ort_pkg}
  URL_HASH SHA256=${_ort_sha}
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(onnxruntime_bin)

add_library(pipo_onnxruntime SHARED IMPORTED GLOBAL)
target_include_directories(pipo_onnxruntime SYSTEM INTERFACE ${onnxruntime_bin_SOURCE_DIR}/include)
set(_lib ${onnxruntime_bin_SOURCE_DIR}/lib)
if(WIN32)
  set_target_properties(pipo_onnxruntime PROPERTIES
    IMPORTED_LOCATION ${_lib}/onnxruntime.dll IMPORTED_IMPLIB ${_lib}/onnxruntime.lib)
  set(PIPO_ONNX_RUNTIME_FILE ${_lib}/onnxruntime.dll)
elseif(APPLE)
  set_target_properties(pipo_onnxruntime PROPERTIES IMPORTED_LOCATION ${_lib}/libonnxruntime.${_ort_version}.dylib)
  set(PIPO_ONNX_RUNTIME_FILE ${_lib}/libonnxruntime.${_ort_version}.dylib)
else()
  set_target_properties(pipo_onnxruntime PROPERTIES IMPORTED_LOCATION ${_lib}/libonnxruntime.so.${_ort_version})
  set(PIPO_ONNX_RUNTIME_FILE ${_lib}/libonnxruntime.so.1)
endif()

# Modelo: Beat This! "final0" exportado a ONNX, tal como lo publica mosynthkey/beat_this_cpp.
set(PIPO_MODEL_FILE "${CMAKE_BINARY_DIR}/model/beat_this.onnx" CACHE FILEPATH "Modelo ONNX de Beat This!")
set(_model_sha c5c1466e08abdb03fdeb50668a06f244b787d564c212490482231a9cfbe9ccbd)
if(PIPO_MODEL_FILE STREQUAL "${CMAKE_BINARY_DIR}/model/beat_this.onnx")
  file(DOWNLOAD
    https://raw.githubusercontent.com/mosynthkey/beat_this_cpp/07ab790a9ec2eda8093d52d249e3ec4f0510ee72/onnx/beat_this.onnx
    ${PIPO_MODEL_FILE} EXPECTED_HASH SHA256=${_model_sha} TLS_VERIFY ON)
endif()

# Deja la libreria y el modelo junto al ejecutable.
function(pipo_deploy_onnx target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PIPO_ONNX_RUNTIME_FILE} ${PIPO_MODEL_FILE}
            $<TARGET_FILE_DIR:${target}>
    VERBATIM)
  if(APPLE)
    set_target_properties(${target} PROPERTIES BUILD_RPATH "@loader_path" INSTALL_RPATH "@loader_path"
                                               BUILD_WITH_INSTALL_RPATH ON)
  elseif(NOT WIN32)
    set_target_properties(${target} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN"
                                               BUILD_WITH_INSTALL_RPATH ON)
  endif()
endfunction()
