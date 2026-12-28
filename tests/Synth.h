#pragma once
#include <cstdint>
#include <vector>
#include "pipo/AudioBuffer.h"

namespace synth {

// Instantes de beat verdaderos a partir de una curva de BPM(t).
// kind 0: deriva 110.343 -> 111 -> 110.6 (lineal a tramos); 1: salto a mitad; 2: constante.
struct TempoCurve {
    double startBpm = 110.343, midBpm = 111.0, endBpm = 110.6;
    bool step = false; // true: startBpm hasta la mitad, despues midBpm
    double bpmAt(double t, double duration) const;
};

std::vector<double> beatTimes(const TempoCurve& curve, double firstBeat, double duration);

// Click de 1 ms (rafaga amortiguada) en cada instante, con amplitud dada.
void addClick(pipo::AudioBuffer& audio, double time, float amplitude);
pipo::AudioBuffer clickTrack(const std::vector<double>& beats, double duration, double sampleRate, int channels);

// Bateria con hats a contratiempo, bajo sincopado, acordes, ruido e intro sin bateria.
pipo::AudioBuffer band(const std::vector<double>& beats, double duration, double sampleRate,
                       int introBeats, std::uint32_t seed);

// Bateria con compases conocidos: position[i] es la posicion del beat i en su compas (0 = primer
// tiempo, con bombo, plato y cambio de acorde). Entre los beats `silentFrom` y `silentTo` no hay
// pulso: solo un colchon sostenido y ruido.
pipo::AudioBuffer bars(const std::vector<double>& beats, const std::vector<int>& position, double duration,
                       double sampleRate, std::uint32_t seed, int silentFrom = -1, int silentTo = -1);

} // namespace synth
