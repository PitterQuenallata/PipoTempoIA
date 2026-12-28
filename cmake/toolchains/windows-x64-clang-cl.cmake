# Compilacion cruzada a Windows x64 desde macOS con clang-cl y lld-link (ABI de MSVC).
# Necesita LLVM, lld-link y el CRT + SDK de Windows con la disposicion de xwin (crt/ y sdk/).
# Variables (de CMake o de entorno): PIPO_XWIN_DIR, PIPO_LLVM_DIR, PIPO_LLD_LINK.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

macro(pipo_setting name default)
  if(NOT ${name})
    if(DEFINED ENV{${name}})
      set(${name} "$ENV{${name}}")
    else()
      set(${name} "${default}")
    endif()
  endif()
endmacro()
pipo_setting(PIPO_XWIN_DIR "$ENV{HOME}/Library/Caches/cargo-xwin/xwin")
pipo_setting(PIPO_LLVM_DIR "/opt/homebrew/opt/llvm/bin")
pipo_setting(PIPO_LLD_LINK "/opt/homebrew/bin/lld-link")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES PIPO_XWIN_DIR PIPO_LLVM_DIR PIPO_LLD_LINK)
if(NOT EXISTS "${PIPO_XWIN_DIR}/crt/include" OR NOT EXISTS "${PIPO_XWIN_DIR}/sdk/include")
  message(FATAL_ERROR "No esta el SDK de Windows en ${PIPO_XWIN_DIR} (define PIPO_XWIN_DIR)")
endif()

set(CMAKE_C_COMPILER "${PIPO_LLVM_DIR}/clang-cl")
set(CMAKE_CXX_COMPILER "${PIPO_LLVM_DIR}/clang-cl")
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_LINKER "${PIPO_LLD_LINK}" CACHE FILEPATH "")
set(CMAKE_AR "${PIPO_LLVM_DIR}/llvm-lib" CACHE FILEPATH "")
set(CMAKE_RC_COMPILER "${PIPO_LLVM_DIR}/llvm-rc" CACHE FILEPATH "")
set(CMAKE_MT "${PIPO_LLVM_DIR}/llvm-mt" CACHE FILEPATH "")

# CRT estatico: no hace falta el redistribuible de VC++ para nuestro codigo.
# La politica es para los subproyectos antiguos (ggml).
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_flags "-Wno-unused-command-line-argument")
set(_rc_flags "")
foreach(dir crt/include sdk/include/ucrt sdk/include/um sdk/include/shared sdk/include/winrt)
  string(APPEND _flags " /imsvc \"${PIPO_XWIN_DIR}/${dir}\"")
  string(APPEND _rc_flags " -I \"${PIPO_XWIN_DIR}/${dir}\"")
endforeach()
# Sin rutas de este ordenador dentro de los binarios (__FILE__).
string(APPEND _flags " \"/clang:-ffile-prefix-map=${_root}=.\" \"/clang:-ffile-prefix-map=${PIPO_XWIN_DIR}=xwin\"")
set(CMAKE_C_FLAGS_INIT "${_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_flags}")
set(CMAKE_RC_FLAGS_INIT "${_rc_flags}")

set(_link "")
foreach(dir crt/lib/x86_64 sdk/lib/um/x86_64 sdk/lib/ucrt/x86_64)
  string(APPEND _link " /libpath:\"${PIPO_XWIN_DIR}/${dir}\"")
endforeach()
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_link}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_link}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_link}")

set(CMAKE_FIND_ROOT_PATH "${PIPO_XWIN_DIR}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
