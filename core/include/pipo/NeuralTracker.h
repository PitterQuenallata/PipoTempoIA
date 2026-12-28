#pragma once
#include <filesystem>
#include <memory>
#include <vector>
#include "pipo/BeatTracker.h"
#include "pipo/OnsetEnvelope.h"

namespace pipo {

// Salida cuadro a cuadro de la red (logits).
struct Activations {
    double fps = 50;
    std::vector<float> beat, downbeat;
};

class ActivationModel {
public:
    virtual ~ActivationModel() = default;
    virtual Activations run(const AudioBuffer& audio, const Job& job) = 0;
};

// Beat This! sobre ONNX Runtime. Lanza pipo::Error si falta el modelo o si la libreria se
// compilo sin PIPO_WITH_ONNX.
std::unique_ptr<ActivationModel> makeBeatThisModel(const std::filesystem::path& modelPath);
bool builtWithOnnx();

// Picos como el posprocesado "minimal" oficial de Beat This! (sin DBN), en segundos.
struct Peaks {
    std::vector<double> beats, downbeats;
};
Peaks pickPeaks(const Activations& activations);

// Convierte las activaciones en una secuencia de beats a un unico nivel metrico.
// `mono` puede estar vacio: entonces no se refina con los onsets.
BeatTrackResult decodeActivations(const Activations& activations, const std::vector<float>& mono,
                                  double sampleRate, const OnsetEnvelope* onsets, const TrackOptions& options);

// Hibrido: la red decide pulso, nivel metrico y compases; los onsets afinan la posicion.
// Ademas compara con el motor clasico para marcar zonas dudosas.
class AiBeatTracker : public BeatTracker {
public:
    explicit AiBeatTracker(std::unique_ptr<ActivationModel> model, bool compareWithDsp = true)
        : model_(std::move(model)), compare_(compareWithDsp) {}
    BeatTrackResult track(const AudioBuffer& audio, const TrackOptions& options, const Job& job) override;

private:
    std::unique_ptr<ActivationModel> model_;
    bool compare_;
};

} // namespace pipo
