// Ruta como texto UTF-8. En Windows path::string() usa la pagina de codigos local y puede fallar.
#pragma once
#include <filesystem>
#include <string>

namespace pipo {

inline std::string pathText(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
#else
    return path.string();
#endif
}

} // namespace pipo
