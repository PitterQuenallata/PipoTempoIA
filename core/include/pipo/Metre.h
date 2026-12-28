// Compas (4/4, 3/4, 2/4, 6/8) a partir de los primeros tiempos, los acentos y la subdivision.
#pragma once
#include <vector>
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipo {

enum class Metre { none = 0, fourFour, threeFour, twoFour, sixEight };

struct Accents {
    std::vector<double> strength; // acento de cada pulso (ataque y grave)
    bool ternary = false;         // cada pulso se divide en tres
};
Accents measureAccents(const AudioBuffer& audio, const std::vector<double>& beatTimes, const Job& job = {});

struct MetreEstimate {
    Metre metre = Metre::fourFour, alternative = Metre::none;
    double confidence = 0;
    bool ambiguous = false;       // las pruebas estan muy igualadas
    int beatsPerBar = 4;          // en pulsos detectados
    double quartersPerBeat = 1;   // negras que dura un pulso detectado
    bool ternaryBeat = false;
};
// `downbeat`: probabilidad por pulso de ser primer tiempo; vacio si el motor no la da.
MetreEstimate estimateMetre(const std::vector<double>& downbeat, const Accents& accents);

// Pulsos por compas y negras por pulso de un compas elegido a mano.
void applyMetre(MetreEstimate& estimate, Metre chosen);

const char* metreName(Metre metre); // "4/4"...

} // namespace pipo
