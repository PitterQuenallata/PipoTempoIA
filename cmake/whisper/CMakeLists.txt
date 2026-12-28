# whisper.cpp (MIT), v1.9.6, enlazado estaticamente. Directorio aparte para que sus ajustes no toquen al resto.
include(FetchContent)
FetchContent_Declare(whisper
  URL https://github.com/ggml-org/whisper.cpp/archive/96ec4d9823e9d0211944172da35f9f29134af990.tar.gz # v1.9.6
  URL_HASH SHA256=4d46e659151f31535b3947e322a58b0c604d3cbe93dfb284294e989a19d25ad7
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(whisper)

# Un anfitrion puede cargar otro plugin con otra version de ggml: ningun simbolo sale del paquete...
set(CMAKE_POLICY_DEFAULT_CMP0063 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_OBJC_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# ...y su unica clase de Objective-C (ese espacio de nombres es comun a todo el proceso) lleva otro nombre.
add_compile_definitions(GGMLMetalClass=PipoTempoGGMLMetalClass)
if(NOT MSVC)
  add_compile_options("-ffile-prefix-map=${whisper_SOURCE_DIR}=whisper.cpp" -w)
endif()

set(BUILD_SHARED_LIBS OFF)
set(WHISPER_BUILD_EXAMPLES OFF)
set(WHISPER_BUILD_TESTS OFF)
set(WHISPER_BUILD_SERVER OFF)
set(GGML_NATIVE OFF)   # que valga en otros equipos, no solo en el que compila
set(GGML_OPENMP OFF)   # dos bibliotecas de OpenMP en el mismo anfitrion dan problemas
set(GGML_CCACHE OFF)
set(GGML_BACKEND_DL OFF)
if(APPLE)
  set(GGML_METAL ON)
  set(GGML_METAL_EMBED_LIBRARY ON) # los sombreadores de Metal van dentro del binario
else()
  set(GGML_METAL OFF)
endif()
add_subdirectory(${whisper_SOURCE_DIR} ${whisper_BINARY_DIR} EXCLUDE_FROM_ALL)
