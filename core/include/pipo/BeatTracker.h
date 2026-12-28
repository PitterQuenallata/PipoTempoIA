#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipo {

struct Beat {
    double time = 0;     // segundos en el audio de origen
    double weight = 0;   // fiabilidad 0..1 para el mapa; 0 = sin apoyo (se interpolara)
    double evidence = 0; // fuerza de la prueba de que ahi hay un beat, 0..1
    double downbeat = -1; // probabilidad de ser primer tiempo de compas; -1 = no se sabe
    int agree = -1;       // 1/0: el otro motor coincide o no; -1 = no comparado
};

// Primer tiempo de compas oido por la red (su instante propio, que puede no coincidir con un pulso).
struct Downbeat {
    double time = 0, probability = 0;
};

struct BeatTrackResult {
    std::vector<Beat> beats; // consecutivos: el indice es el numero de beat
    double bpm = 0;          // tempo global estimado
    std::vector<Downbeat> downbeats; // vacio si el motor no los da por separado
    std::string engine;      // "dsp" o "ai"
    double snapBiasMs = 0;   // ataque menos instante de la red (mediana), solo motor "ai"
};

struct TrackOptions {
    std::optional<double> hintBpm;   // acota la busqueda a +-10 % del valor
    std::optional<double> octaveRef; // solo decide entre x1/2, x1 y x2
    bool compare = true;             // motor "ai": contrastar ademas con el motor clasico
};

// Interfaz para poder sustituir el detector (p. ej. por un modelo ONNX).
class BeatTracker {
public:
    virtual ~BeatTracker() = default;
    virtual BeatTrackResult track(const AudioBuffer& audio, const TrackOptions& options, const Job& job) = 0;
};

// Autocorrelacion + programacion dinamica (Ellis) + refinado en el dominio del tiempo.
class DpBeatTracker : public BeatTracker {
public:
    BeatTrackResult track(const AudioBuffer& audio, const TrackOptions& options, const Job& job) override;
};

} // namespace pipo
