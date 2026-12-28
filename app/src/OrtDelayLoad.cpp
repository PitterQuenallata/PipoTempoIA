// Windows: cargar onnxruntime.dll desde la carpeta del propio binario. System32 trae una version
// antigua con el mismo nombre, y dentro de un DAW la carpeta del plugin no se busca sola.
// Requiere /DELAYLOAD:onnxruntime.dll. Sin probar todavia en Windows.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <delayimp.h>

#include <string>

namespace {

FARPROC WINAPI loadFromHere(unsigned notification, PDelayLoadInfo info) {
    if (notification != dliNotePreLoadLibrary || _stricmp(info->szDll, "onnxruntime.dll") != 0) return nullptr;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&loadFromHere), &self))
        return nullptr;
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size())));
    path = path.substr(0, path.find_last_of(L"\\/") + 1) + L"onnxruntime.dll";
    return reinterpret_cast<FARPROC>(LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = loadFromHere;
#endif
