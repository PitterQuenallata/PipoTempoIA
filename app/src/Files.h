// Carpetas que varias instancias (o varios hilos) pueden crear a la vez. juce::File::createDirectory
// falla si otro crea la misma carpeta entre su comprobacion y el mkdir.
#pragma once
#include <juce_core/juce_core.h>

#include <filesystem>

#include "Text.h"

namespace pipoapp {

// Crea la carpeta y las que falten. Vale que ya exista.
inline bool ensureFolder(const juce::File& folder) {
    std::error_code error;
    std::filesystem::create_directories(toPath(folder), error);
    return folder.isDirectory();
}

// Crea una carpeta que no existia ("nombre", "nombre 2"...) y es solo de quien llama. Vacia si no se puede.
inline juce::File claimFolder(const juce::File& parent, const juce::String& name) {
    if (!ensureFolder(parent)) return {};
    for (int n = 1; n < 1000; ++n) {
        const auto folder = parent.getChildFile(n == 1 ? name : name + " " + juce::String(n));
        std::error_code error;
        if (std::filesystem::create_directory(toPath(folder), error)) return folder; // solo si la creamos nosotros
        if (error && !folder.exists()) break;
    }
    return {};
}

} // namespace pipoapp
