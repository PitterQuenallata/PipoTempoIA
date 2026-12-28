// Tempo, compas, acordes y letra como MIDI; hoja de acordes por compases; letra en LRC, SRT y texto.
#pragma once
#include "Controller.h"
#include "LyricsPanel.h"

namespace pipoapp {

// Negras por minuto que hay que poner en el DAW para `bpm` pulsos detectados por minuto.
double dawBpm(const Snapshot& snapshot, double bpm);
double chosenBpm(const Snapshot& snapshot); // destino, o el sugerido
// Cambios de tempo y de compas del audio que se ve (el primero, en el compas 1).
struct TempoMark {
    double beat = 0;      // pulso desde el principio
    long long bar = 1;
    double bpm = 0;       // negras por minuto, como lo cuenta el DAW
    int numerator = 4, denominator = 4;
};
std::vector<TempoMark> tempoMarks(const Snapshot& snapshot);
juce::String tempoSummary(const std::vector<TempoMark>& marks); // "Compás 1: 135 · Compás 115: 120"
// Lo que puede desviarse el MIDI (microsegundos enteros por negra) en 10 minutos, en ms.
double midiDriftMs(const std::vector<TempoMark>& marks);
juce::String tempoMapText(const Snapshot& snapshot); // la tabla para escribirla en Logic
bool writeMidi(const Snapshot& snapshot, bool latin, const juce::File& file);
juce::String chordSheet(const Snapshot& snapshot, bool latin);
// Con `result` (y habiendo resultado) los tiempos son los del audio procesado; si no, los del original.
// Las lineas sin hora solo salen en texto y en la hoja con acordes (sin acordes).
juce::String lyricsExport(const Snapshot& snapshot, LyricExport format, bool result, bool latin, bool simple);
std::vector<int> syllableStarts(const juce::String& word); // posiciones de las silabas (español)

} // namespace pipoapp
