// Acordes, tonalidad y notas de una cancion entera.
// Portado de PipoEdit (core/src/harmony.cpp), del mismo autor; ver THIRD_PARTY.md.
#pragma once
#include <array>
#include <vector>
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipo {

// Calidades: 0 mayor, 1 menor, 2 septima, 3 maj7, 4 m7, 5 disminuido, 6 sus4, 7 sus2.
struct Chord {
    double start = 0, end = 0; // segundos
    int root = -1;             // 0 = Do ... 11 = Si; -1 = sin acorde
    int quality = 0;
    float confidence = 0;
    bool operator==(const Chord&) const = default;
};

struct Harmony {
    static constexpr int kLowNote = 28, kNoteCount = 68, kStates = 97;
    std::vector<Chord> chords; // cambios libres (sin pulsos)
    int key = -1;
    bool minor = false;
    double keyConfidence = 0;  // 0..1: ventaja sobre la siguiente tonalidad
    bool relativeClose = false; // la relativa mayor/menor encaja casi igual
    double tuning = 0;          // cents respecto a La 440

    double hop = 0, duration = 0;
    std::vector<std::array<float, kNoteCount>> notes;  // por cuadro, 0..1
    std::vector<std::array<float, kStates>> scores;    // puntuacion de cada acorde por cuadro
    std::array<float, kStates> bias{};

    // Acordes cuyos cambios solo caen en `times` (pulsos, crecientes). Sin pulsos, `chords`.
    std::vector<Chord> snapped(const std::vector<double>& times) const;
    // Intensidad 0..1 de cada nota MIDI en un instante.
    std::array<float, 128> notesAt(double seconds) const;
};

int relativeKey(int key, bool minor); // tonica de la relativa

Harmony analyzeHarmony(const AudioBuffer& audio, const Job& job = {});

// Remuestreo limitado en banda (sinc con ventana), para el analisis.
std::vector<float> resample(const std::vector<float>& input, double fromRate, double toRate, const Job& job = {});

} // namespace pipo
