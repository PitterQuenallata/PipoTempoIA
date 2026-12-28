#pragma once
#include <vector>

namespace pipo {

struct BarEstimate {
    int beatsPerBar = 4;
    int phase = 0;          // los primeros tiempos son los beats con indice % beatsPerBar == phase
    double confidence = 0;  // 0..1: acuerdo entre la rejilla y los primeros tiempos detectados
    std::vector<int> position; // posicion de cada beat dentro de su compas (permite compases irregulares)
};

// `downbeat` es la probabilidad por beat consecutivo. Con forcedBeatsPerBar > 0 no se estima
// la longitud, solo la fase.
BarEstimate estimateBars(const std::vector<double>& downbeat, int forcedBeatsPerBar = 0);

} // namespace pipo
