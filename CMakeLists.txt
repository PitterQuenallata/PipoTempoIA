cmake_minimum_required(VERSION 3.24)
option(PIPO_BUILD_APP "Compilar la app y los plugins (JUCE)" OFF)
# ONNX Runtime 1.23 para macOS pide como minimo 13.4.
if(PIPO_BUILD_APP AND APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 13.4 CACHE STRING "macOS minimo" FORCE)
endif()
project(pipoTempoIA VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Tipo de compilacion" FORCE)
endif()

option(PIPO_USE_ACCELERATE "FFT de Accelerate en Apple (Signalsmith Linear)" ON)
option(PIPO_BUILD_TESTS "Compilar las pruebas" ON)

# Dependencias fijadas a commit. Son solo cabeceras: se descargan sin usar sus CMakeLists
# (SOURCE_SUBDIR inexistente).
include(FetchContent)
FetchContent_Declare(signalsmith_stretch
  GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
  GIT_TAG a670068d9aeb64913331d5cc29337b19a457a7df # 1.4.0
  SOURCE_SUBDIR no-cmake)
FetchContent_Declare(signalsmith_linear
  GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
  GIT_TAG 7bb1c8f36794d6980080ce817c91f8da8fe56a66 # 0.6.6
  SOURCE_SUBDIR no-cmake)
FetchContent_Declare(dr_libs
  GIT_REPOSITORY https://github.com/mackron/dr_libs.git
  GIT_TAG 35b5c392cc15456736c440a68dbe073178bbffe0 # wav-0.14.6
  SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(signalsmith_stretch signalsmith_linear dr_libs)

option(PIPO_WITH_ONNX "Motor de IA (Beat This! sobre ONNX Runtime)" ON)
if(PIPO_WITH_ONNX)
  include(cmake/OnnxRuntime.cmake)
endif()

add_library(pipo_core STATIC
  core/src/Bars.cpp
  core/src/Harmony.cpp
  core/src/Metre.cpp
  core/src/BarFix.cpp
  core/src/BeatTracker.cpp
  core/src/NeuralTracker.cpp
  core/src/OnnxBeatModel.cpp
  core/src/Conformer.cpp
  core/src/OnsetEnvelope.cpp
  core/src/SignalsmithStretcher.cpp
  core/src/TempoMap.cpp
  core/src/TimeGrid.cpp
  core/src/Sections.cpp
  core/src/WavIO.cpp)
target_include_directories(pipo_core PUBLIC core/include)
target_include_directories(pipo_core SYSTEM PRIVATE
  ${signalsmith_stretch_SOURCE_DIR}
  ${signalsmith_linear_SOURCE_DIR}/include
  ${dr_libs_SOURCE_DIR})
if(PIPO_WITH_ONNX)
  target_compile_definitions(pipo_core PRIVATE PIPO_WITH_ONNX)
  target_link_libraries(pipo_core PRIVATE pipo_onnxruntime)
endif()
if(APPLE AND PIPO_USE_ACCELERATE)
  target_compile_definitions(pipo_core PRIVATE SIGNALSMITH_USE_ACCELERATE ACCELERATE_NEW_LAPACK)
  target_link_libraries(pipo_core PUBLIC "-framework Accelerate")
endif()
if(MSVC)
  target_compile_options(pipo_core PRIVATE /W4 /bigobj /utf-8)
else()
  target_compile_options(pipo_core PRIVATE -Wall -Wextra)
endif()

add_executable(pipotempo cli/main.cpp)
target_link_libraries(pipotempo PRIVATE pipo_core)
if(MSVC)
  target_compile_options(pipotempo PRIVATE /utf-8)
endif()
if(PIPO_WITH_ONNX)
  pipo_deploy_onnx(pipotempo)
endif()

if(PIPO_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(PIPO_BUILD_APP)
  enable_language(C)
  add_subdirectory(app)
endif()
