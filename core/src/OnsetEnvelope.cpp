#include "pipo/OnsetEnvelope.h"

#include "Dsp.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace pipo {
namespace {

using dsp::Fft;
using dsp::kPi;

double hzToMel(double f) { return 2595.0 * std::log10(1.0 + f / 700.0); }
double melToHz(double m) { return 700.0 * (std::pow(10.0, m / 2595.0) - 1.0); }

struct MelBand {
    std::size_t first = 0;
    std::vector<float> weights;
    bool low = false;
};

std::vector<MelBand> makeMelBands(int count, std::size_t fftSize, double sampleRate) {
    const double lo = hzToMel(30.0), hi = hzToMel(std::min(16000.0, sampleRate * 0.5));
    std::vector<MelBand> bands;
    const double binHz = sampleRate / static_cast<double>(fftSize);
    for (int b = 0; b < count; ++b) {
        const double f0 = melToHz(lo + (hi - lo) * b / (count + 1));
        const double f1 = melToHz(lo + (hi - lo) * (b + 1) / (count + 1));
        const double f2 = melToHz(lo + (hi - lo) * (b + 2) / (count + 1));
        MelBand band;
        band.low = f1 < 200.0;
        band.first = static_cast<std::size_t>(f0 / binHz) + 1;
        for (std::size_t k = band.first; static_cast<double>(k) * binHz < f2 && k <= fftSize / 2; ++k) {
            const double f = static_cast<double>(k) * binHz;
            band.weights.push_back(static_cast<float>(f < f1 ? (f - f0) / (f1 - f0) : (f2 - f) / (f2 - f1)));
        }
        if (!band.weights.empty()) bands.push_back(std::move(band));
    }
    return bands;
}

} // namespace

OnsetEnvelope computeOnsetEnvelope(const std::vector<float>& mono, double sampleRate, const Job& job) {
    std::size_t fftSize = 512;
    while (static_cast<double>(fftSize) < sampleRate * 0.02) fftSize *= 2;
    const auto hop = static_cast<std::size_t>(sampleRate * 0.004);
    const std::size_t frames = mono.size() / hop + 1;

    float peak = 0;
    for (float v : mono) peak = std::max(peak, std::abs(v));
    const float gain = peak > 0 ? 1.0f / peak : 1.0f;

    const auto bands = makeMelBands(64, fftSize, sampleRate);
    std::vector<float> window(fftSize);
    for (std::size_t i = 0; i < fftSize; ++i)
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(fftSize)));

    Fft fft(fftSize);
    std::vector<std::complex<float>> x(fftSize);
    constexpr int lag = 2;
    std::vector<std::vector<float>> history(lag + 1, std::vector<float>(bands.size(), 0.0f));
    std::vector<float> flux(frames, 0.0f);

    for (std::size_t t = 0; t < frames; ++t) {
        const auto centre = static_cast<std::ptrdiff_t>(t * hop);
        for (std::size_t i = 0; i < fftSize; ++i) {
            const auto p = centre - static_cast<std::ptrdiff_t>(fftSize / 2) + static_cast<std::ptrdiff_t>(i);
            const float s = (p >= 0 && p < static_cast<std::ptrdiff_t>(mono.size())) ? mono[static_cast<std::size_t>(p)] : 0.0f;
            x[i] = s * gain * window[i];
        }
        fft.run(x);

        auto& cur = history[t % (lag + 1)];
        const auto& prev = history[(t + 1) % (lag + 1)]; // frame t - lag
        float all = 0, low = 0;
        int lowCount = 0;
        for (std::size_t b = 0; b < bands.size(); ++b) {
            float e = 0;
            for (std::size_t k = 0; k < bands[b].weights.size(); ++k)
                e += bands[b].weights[k] * std::abs(x[bands[b].first + k]);
            cur[b] = std::log1p(10.0f * e);
            const float d = std::max(0.0f, cur[b] - prev[b]);
            all += d;
            if (bands[b].low) {
                low += d;
                ++lowCount;
            }
        }
        // Los graves (bombo, bajo) pesan mas: ayudan a no engancharse al contratiempo.
        flux[t] = all / static_cast<float>(bands.size()) + (lowCount ? low / static_cast<float>(lowCount) : 0.0f);

        if (t % 2048 == 0) job.report(static_cast<double>(t) / static_cast<double>(frames));
    }

    // Media local (+-0.25 s) restada, y normalizacion.
    OnsetEnvelope env;
    env.hopSeconds = static_cast<double>(hop) / sampleRate;
    env.values.assign(frames, 0.0f);
    std::vector<double> sum(frames + 1, 0.0);
    for (std::size_t t = 0; t < frames; ++t) sum[t + 1] = sum[t] + flux[t];
    const auto half = static_cast<std::size_t>(0.25 / env.hopSeconds);
    double sq = 0;
    for (std::size_t t = 0; t < frames; ++t) {
        const std::size_t a = t > half ? t - half : 0, b = std::min(frames, t + half + 1);
        const double v = std::max(0.0, flux[t] - (sum[b] - sum[a]) / static_cast<double>(b - a));
        env.values[t] = static_cast<float>(v);
        sq += v * v;
    }
    const double sd = std::sqrt(sq / static_cast<double>(frames));
    if (sd > 0)
        for (float& v : env.values) v = static_cast<float>(v / sd);
    return env;
}

} // namespace pipo
