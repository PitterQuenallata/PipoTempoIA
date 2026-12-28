#include "pipo/SignalsmithStretcher.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "signalsmith-stretch.h"

namespace pipo {
namespace {

// Vista de la entrada desplazada, con silencio fuera del archivo.
struct InputView {
    const AudioBuffer* audio;
    std::int64_t start;
    struct Channel {
        const std::vector<float>* data;
        std::int64_t start;
        float operator[](int i) const {
            const std::int64_t p = start + i;
            return (p >= 0 && p < static_cast<std::int64_t>(data->size())) ? (*data)[static_cast<std::size_t>(p)] : 0.0f;
        }
    };
    Channel operator[](int c) const { return {&audio->channels[static_cast<std::size_t>(c)], start}; }
};

} // namespace

// Latencias (README de la libreria): el "instante de proceso" va inputLatency() muestras
// por detras de la entrada suministrada y outputLatency() por delante de la salida.
// Por tanto: al haber producido k muestras, la entrada entregada llega hasta
// posicion(k) + inputLatency(), y las primeras outputLatency() muestras se descartan.
AudioBuffer SignalsmithStretcher::warp(const AudioBuffer& input, std::size_t outputFrames,
                                       const PositionFn& sourcePosition, const Job& job) {
    const int channels = input.numChannels();
    signalsmith::stretch::SignalsmithStretch<float> stretch(1234L); // semilla fija: salida reproducible
    stretch.presetDefault(channels, static_cast<float>(input.sampleRate));
    const std::int64_t inLatency = stretch.inputLatency();
    const std::int64_t outLatency = stretch.outputLatency();

    AudioBuffer out(channels, outputFrames, input.sampleRate);

    // Se procesa de intervalo en intervalo de sintesis, de modo que cada espectro nuevo se
    // calcula al principio de una llamada, con la entrada entregada hasta ese momento.
    const std::int64_t interval = stretch.intervalSamples();
    // Entrada que deberia estar entregada cuando se han producido `produced` muestras.
    const auto inputEnd = [&](std::int64_t produced) {
        return sourcePosition(static_cast<double>(produced)) + static_cast<double>(inLatency);
    };

    std::int64_t fed = static_cast<std::int64_t>(std::llround(inputEnd(0)));
    {
        const int length = stretch.seekLength();
        const double rate = (inputEnd(outLatency) - inputEnd(0)) / static_cast<double>(outLatency);
        stretch.seek(InputView{&input, fed - length}, length, rate);
    }

    std::vector<std::vector<float>> scratch(static_cast<std::size_t>(channels),
                                            std::vector<float>(static_cast<std::size_t>(interval)));
    std::vector<float*> pointers;
    for (auto& s : scratch) pointers.push_back(s.data());

    const std::int64_t total = static_cast<std::int64_t>(outputFrames) + outLatency;
    for (std::int64_t produced = 0; produced < total; produced += interval) {
        job.report(static_cast<double>(produced) / static_cast<double>(total));
        // El avance de entrada es siempre intervalo + numero par. Signalsmith reutiliza el
        // analisis anterior si el avance difiere en <= 1 muestra del intervalo, lo que
        // desafina ~1 cent cuando la proporcion es casi 1; asi difiere en 0 o en >= 2.
        // El redondeo es sobre la posicion absoluta: error <= 1 muestra, sin acumulacion.
        const double excess = inputEnd(produced + interval) - static_cast<double>(fed + interval);
        const std::int64_t advance = std::max<std::int64_t>(0, interval + 2 * std::llround(excess / 2));
        stretch.process(InputView{&input, fed}, static_cast<int>(advance), pointers, static_cast<int>(interval));
        fed += advance;
        for (std::int64_t i = 0; i < interval; ++i) {
            const std::int64_t at = produced + i - outLatency; // descartar el preroll
            if (at < 0 || at >= static_cast<std::int64_t>(outputFrames)) continue;
            for (int c = 0; c < channels; ++c)
                out.channels[static_cast<std::size_t>(c)][static_cast<std::size_t>(at)] =
                    scratch[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)];
        }
    }
    job.report(1.0);
    return out;
}

} // namespace pipo
