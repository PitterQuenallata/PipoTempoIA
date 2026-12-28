// Escucha del original o del resultado, con metronomo. El hilo de audio nunca bloquea ni reserva memoria.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "Edits.h"
#include "pipo/Conformer.h"

namespace pipoapp {

struct Click {
    double time = 0;
    int level = 0;       // 2: tiempo 1; 1: acento medio; 0: pulso; -1: subdivision
    bool always = false; // cuenta de entrada: suena aunque el metronomo este quitado
};
float clickSample(const Click& click, double sinceStart); // el mismo sonido en la escucha y al exportar

// Original <-> resultado (con sus recortes): instantes musicalmente equivalentes.
struct TimeMapping {
    pipo::TempoMap map;
    double firstBeat = 0, leadBeats = 0, targetBpm = 0;
    Timeline timeline;
    pipo::TimeGrid grid; // mapa de la salida sin recortes; vacio: tempo fijo targetBpm
    // Segundos de la salida sin recortes en los que suena un instante del original.
    double toBaseSeconds(double sourceTime) const {
        const double beat = map.beatAt(sourceTime) - firstBeat + leadBeats;
        return grid.empty() ? beat * 60.0 / targetBpm : grid.seconds(beat);
    }
    double toResult(double sourceTime) const { return timeline.toEdited(toBaseSeconds(sourceTime)); }
    double toSource(double resultTime) const {
        const double base = timeline.toBase(resultTime);
        return map.timeAt((grid.empty() ? base * targetBpm / 60.0 : grid.beat(base)) - leadBeats + firstBeat);
    }
};

// Inmutable una vez publicado.
struct PreviewData : TimeMapping {
    std::shared_ptr<const pipo::AudioBuffer> source, result; // result puede faltar
    std::vector<Click> sourceClicks, resultClicks; // ordenados
    std::uint64_t id = 0;                          // lo pone el reproductor
};

class PreviewPlayer {
public:
    // Desde cualquier hilo salvo el de audio.
    void setData(std::shared_ptr<PreviewData> data);

    void setPlaying(bool shouldPlay) { playing_ = shouldPlay; }
    bool isPlaying() const { return playing_; }
    void setUseResult(bool b) { useResult_ = b; }
    bool useResult() const { return useResult_; }
    void setMetronome(bool b) { metronome_ = b; }
    bool metronome() const { return metronome_; }
    void setVolume(float v) { volume_ = juce::jlimit(0.0f, 1.0f, v); }
    float volume() const { return volume_; }

    // Posiciones en segundos del audio ORIGINAL.
    void seek(double sourceTime);
    void rewind() { seek(-1.0e9); }
    double position() const;
    std::uint32_t blocksPlayed() const { return blocks_; }

    // Hilo de audio. Sin reproducir, deja el buffer como esta.
    void process(juce::AudioBuffer<float>& buffer, double sampleRate) noexcept;

private:
    juce::SpinLock lock_;
    std::shared_ptr<PreviewData> data_; // protegido por lock_
    std::uint64_t nextId_ = 1;          // protegido por lock_

    std::atomic<bool> playing_{false}, useResult_{false}, metronome_{false};
    std::atomic<float> volume_{0.8f};
    std::atomic<double> seekTarget_{0}, sourceTime_{0};
    std::atomic<std::uint32_t> seekGeneration_{0}, seenSeek_{0}, blocks_{0};

    // Solo del hilo de audio.
    double streamTime_ = 0;
    std::uint64_t dataId_ = 0;
    bool streamIsResult_ = false;
};

} // namespace pipoapp
