// Textos de la interfaz (en español, UTF-8) y formato de valores.
#pragma once
#include <juce_core/juce_core.h>
#include <filesystem>

namespace pipoapp {

inline juce::String tx(const char* utf8) { return juce::String::fromUTF8(utf8); }

// Sin ceros sobrantes: 111, 110.5, 110.343.
inline juce::String bpmText(double bpm) {
    juce::String s(bpm, 3);
    if (s.containsChar('.')) s = s.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    return s;
}

inline juce::String clockText(double seconds) {
    const int s = juce::jmax(0, static_cast<int>(seconds));
    return juce::String(s / 60) + ":" + juce::String(s % 60).paddedLeft('0', 2);
}

inline std::filesystem::path toPath(const juce::File& file) {
#ifdef _WIN32
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path(file.getFullPathName().toStdString());
#endif
}

// Motivo de un tramo dudoso, tal como lo da el nucleo, en lenguaje llano.
inline juce::String reasonText(const std::string& reason) {
    if (reason == "poca evidencia de pulso") return tx("Casi no se oye el pulso");
    if (reason == "los motores de IA y clasico no coinciden") return tx("Los dos métodos de detección no coinciden");
    if (reason.rfind("tempo irregular", 0) == 0) return tx("Tempo irregular: puede sobrar o faltar algún pulso");
    if (reason == "compas irregular") return tx("Compás irregular: un compás más corto o más largo");
    return tx(reason.c_str());
}

// Mensajes de pipo::Error (sin acentos en el nucleo) en español correcto.
inline juce::String errorText(const std::string& message) {
    struct Entry {
        const char* prefix;
        const char* text;
    };
    static constexpr Entry entries[] = {
        {"Audio demasiado corto", "El audio es demasiado corto. Hacen falta al menos unos segundos con pulso."},
        {"El audio esta en silencio", "El archivo está en silencio."},
        {"No se han detectado suficientes beats", "No se encuentra un pulso claro (audio sin ritmo o demasiado corto)."},
        {"La red no detecta", "No se encuentra un pulso claro (audio sin ritmo o demasiado corto)."},
        {"Formato de audio no admitido", "Este formato de audio no se admite."},
        {"El audio contiene valores no finitos", "El archivo está dañado: contiene valores no válidos."},
        {"El BPM destino", "El BPM destino debe estar entre 40 y 240."},
        {"El mapa de tempo resultante", "Con ese tempo el resultado no tiene sentido. Prueba otro BPM."},
        {"La pista de BPM", "Ese tempo está fuera del rango admitido para este audio."},
        {"No se puede escribir", "No se puede escribir el archivo. Revisa el espacio libre y los permisos."},
        {"Error al escribir", "Falló la escritura del archivo. Revisa el espacio libre en el disco."},
    };
    for (const auto& e : entries)
        if (message.rfind(e.prefix, 0) == 0) return tx(e.text);
    return tx("Algo ha fallado: ") + juce::String::fromUTF8(message.c_str());
}

} // namespace pipoapp
