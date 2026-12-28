#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "pipo/AudioBuffer.h"
#include "pipo/BeatTracker.h"
#include "pipo/Common.h"
#include "pipo/Stretcher.h"
#include "pipo/TempoMap.h"
#include "pipo/TimeGrid.h"

namespace pipo {

// ConformOptions::beatsPerBar: estimar el compas a partir de los primeros tiempos detectados
// (4 si el motor no los detecta).
inline constexpr int kAutoBeatsPerBar = -1;

struct ConformOptions {
    double targetBpm = 0;
    std::optional<double> hintBpm;
    double tightness = 0.5;
    int beatsPerBar = kAutoBeatsPerBar;
    int downbeatOffset = 0; // correccion manual: el primer tiempo esta N beats mas tarde
    bool verify = true;
};

// Tramo del audio de origen con su confianza (0..1). En los tramos dudosos, `reason` la explica.
struct Region {
    double from = 0, to = 0, confidence = 0;
    std::string reason;
};

struct Analysis {
    BeatTrackResult tracking;
    TempoMap map;          // suavizado
    double medianBpm = 0, minBpm = 0, maxBpm = 0; // del mapa, por compases
    double firstBeat = 0;  // indice (en el mapa) del primer beat con onset
    double lastBeat = 0;
    double firstAudible = 0; // segundos
    int beatsPerBar = 4;       // estimado
    int barPhase = -1;         // indice del mapa % beatsPerBar de los primeros tiempos; -1 = desconocido
    double barConfidence = 0;  // 0..1
    std::vector<Region> sections; // confianza por tramos de 10 s
    std::vector<Region> doubtful; // tramos que conviene revisar de oido
};

// Medida de la salida respecto a la rejilla, usando el propio detector.
struct Verification {
    int beats = 0;
    double medianErrorMs = 0, maxErrorMs = 0, meanErrorMs = 0;
    double measuredBpm = 0;
    double driftBpm = 0; // measuredBpm - destino
};

// Plan de warp: el beat b del mapa suena en (b - firstBeat + leadBeats) * 60 / targetBpm.
struct WarpPlan {
    double targetBpm = 0;
    double firstBeat = 0;
    double leadBeats = 0; // multiplo de beatsPerBar
    std::size_t outputFrames = 0;
    int beatsPerBar = 4; // la linea de compas 1 esta en el instante 0 de la salida
    TimeGrid grid;       // vacio: tempo fijo targetBpm

    TimeGrid timeGrid() const { return grid.empty() ? TimeGrid::constant(targetBpm, beatsPerBar) : grid; }
};

struct ConformResult {
    AudioBuffer audio;
    Analysis analysis;
    WarpPlan plan;
    std::optional<Verification> verification;
};

// Orquesta analisis y warp. Lanza pipo::Error (o pipo::Cancelled).
class Conformer {
public:
    Conformer();
    Conformer(std::unique_ptr<BeatTracker> tracker, std::unique_ptr<Stretcher> stretcher);

    Analysis analyze(const AudioBuffer& audio, const TrackOptions& options = {},
                     double tightness = 0.5, const Job& job = {});
    ConformResult conform(const AudioBuffer& audio, const ConformOptions& options, const Job& job = {});

    static WarpPlan plan(const Analysis& analysis, const AudioBuffer& audio, const ConformOptions& options);
    // Error respecto a la rejilla de unos beats detectados en una salida (como ConformOptions::verify).
    static Verification verify(const BeatTrackResult& detected, double targetBpm);
    // Lo mismo contra un mapa de tempo por tramos.
    static Verification verify(const BeatTrackResult& detected, const TimeGrid& grid);
    // Aplica un analisis ya hecho (sirve para warpear varios stems con el mismo mapa).
    AudioBuffer render(const AudioBuffer& audio, const Analysis& analysis, const WarpPlan& plan, const Job& job = {});

private:
    std::unique_ptr<BeatTracker> tracker_;
    std::unique_ptr<Stretcher> stretcher_;
};

} // namespace pipo
