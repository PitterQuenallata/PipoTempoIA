#include "Synth.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace synth {
namespace {
constexpr double kTau = 2.0 * std::numbers::pi;

// Suma `generator(t)` durante `length` s desde `start` en todos los canales.
template <class F>
void add(pipo::AudioBuffer& audio, double start, double length, F&& generator) {
    const double sr = audio.sampleRate;
    const auto first = static_cast<std::ptrdiff_t>(std::ceil(start * sr));
    const auto last = static_cast<std::ptrdiff_t>((start + length) * sr);
    for (auto i = std::max<std::ptrdiff_t>(0, first); i < std::min<std::ptrdiff_t>(last, static_cast<std::ptrdiff_t>(audio.frames())); ++i) {
        const auto v = static_cast<float>(generator(static_cast<double>(i) / sr - start));
        for (auto& c : audio.channels) c[static_cast<std::size_t>(i)] += v;
    }
}
} // namespace

double TempoCurve::bpmAt(double t, double duration) const {
    const double half = duration / 2;
    if (step) return t < half ? startBpm : midBpm;
    if (t < half) return startBpm + (midBpm - startBpm) * t / half;
    return midBpm + (endBpm - midBpm) * (t - half) / half;
}

std::vector<double> beatTimes(const TempoCurve& curve, double firstBeat, double duration) {
    // Integra la fase del beat en pasos de 0.1 ms.
    std::vector<double> beats;
    double phase = 0, next = 0;
    for (double t = firstBeat; t < duration - 0.25; t += 1e-4) {
        const double inc = curve.bpmAt(t + 5e-5, duration) / 60.0 * 1e-4;
        if (phase + inc >= next) {
            beats.push_back(t + 1e-4 * (next - phase) / inc);
            next += 1;
        }
        phase += inc;
    }
    return beats;
}

void addClick(pipo::AudioBuffer& audio, double time, float amplitude) {
    add(audio, time, 0.008, [&](double t) { return amplitude * std::cos(kTau * 2500 * t) * std::exp(-t / 0.0012); });
}

pipo::AudioBuffer clickTrack(const std::vector<double>& beats, double duration, double sampleRate, int channels) {
    pipo::AudioBuffer audio(channels, static_cast<std::size_t>(duration * sampleRate), sampleRate);
    for (double b : beats) addClick(audio, b, 0.8f);
    return audio;
}

pipo::AudioBuffer band(const std::vector<double>& beats, double duration, double sampleRate,
                       int introBeats, std::uint32_t seed) {
    pipo::AudioBuffer audio(2, static_cast<std::size_t>(duration * sampleRate), sampleRate);
    std::mt19937 rng(seed);
    const auto noise = [&] { return static_cast<double>(rng()) / 2147483648.0 - 1.0; };
    const double roots[4] = {55.0, 43.65, 65.41, 49.0};

    for (std::size_t i = 0; i + 1 < beats.size(); ++i) {
        const double t0 = beats[i], beat = beats[i + 1] - beats[i];
        const int inBar = static_cast<int>(i % 4);
        const double root = roots[(i / 4) % 4];

        // Acorde por compas (ataque de 15 ms) y arpegio en cada beat.
        if (inBar == 0)
            add(audio, t0, beat * 4, [&](double t) {
                const double env = std::min(1.0, t / 0.015) * std::exp(-t / 2.5) * 0.06;
                return env * (std::sin(kTau * root * 4 * t) + std::sin(kTau * root * 4 * 1.26 * t) + std::sin(kTau * root * 6 * t));
            });
        const double note = root * 8 * (inBar % 2 ? 1.5 : 1.0);
        add(audio, t0, 0.3, [&](double t) { return 0.07 * std::min(1.0, t / 0.004) * std::exp(-t / 0.12) * std::sin(kTau * note * t); });

        if (static_cast<int>(i) < introBeats) continue;

        // Bombo en 1 y 3, caja en 2 y 4.
        if (inBar % 2 == 0)
            add(audio, t0, 0.25, [&](double t) {
                return 0.5 * std::exp(-t / 0.07) * std::sin(kTau * (50 * t + 2.0 * (1 - std::exp(-t / 0.02))));
            });
        else
            add(audio, t0, 0.18, [&](double t) { return (0.22 * noise() + 0.15 * std::sin(kTau * 190 * t)) * std::exp(-t / 0.045); });

        // Hats a contratiempo, tan fuertes como el resto.
        double prev = 0;
        add(audio, t0 + beat * 0.5, 0.08, [&](double t) {
            const double n = noise(), hp = n - prev;
            prev = n;
            return 0.16 * hp * std::exp(-t / 0.02);
        });
        // Bajo sincopado (semicorcheas 4 y 7 de cada dos beats).
        for (double offset : {inBar % 2 == 0 ? 0.75 : 0.25, 0.5}) {
            if (offset == 0.5 && inBar != 3) continue;
            add(audio, t0 + beat * offset, 0.28, [&](double t) {
                return 0.22 * std::min(1.0, t / 0.008) * std::exp(-t / 0.15) * std::sin(kTau * root * t);
            });
        }
    }
    for (auto& c : audio.channels)
        for (auto& v : c) v += static_cast<float>(0.004 * noise());
    return audio;
}

pipo::AudioBuffer bars(const std::vector<double>& beats, const std::vector<int>& position, double duration,
                       double sampleRate, std::uint32_t seed, int silentFrom, int silentTo) {
    pipo::AudioBuffer audio(2, static_cast<std::size_t>(duration * sampleRate), sampleRate);
    std::mt19937 rng(seed);
    const auto noise = [&] { return static_cast<double>(rng()) / 2147483648.0 - 1.0; };
    const double roots[4] = {55.0, 43.65, 65.41, 49.0};
    int bar = 0;
    for (std::size_t i = 0; i + 1 < beats.size(); ++i) {
        const double t0 = beats[i], beat = beats[i + 1] - beats[i];
        if (position[i] == 0) ++bar;
        const double root = roots[static_cast<std::size_t>(bar) % 4];
        if (static_cast<int>(i) >= silentFrom && static_cast<int>(i) < silentTo) {
            if (static_cast<int>(i) == silentFrom) { // colchon con entrada y salida lentas
                const double length = beats[static_cast<std::size_t>(silentTo)] - t0;
                add(audio, t0, length, [&](double t) {
                    const double env = 0.08 * std::min({1.0, t / 2.0, (length - t) / 2.0});
                    return env * (std::sin(kTau * 220 * t) + std::sin(kTau * 277.2 * t) + std::sin(kTau * 329.6 * t));
                });
            }
            continue;
        }
        const bool down = position[i] == 0;
        if (down) {
            std::size_t next = i + 1;
            while (next + 1 < beats.size() && position[next] != 0) ++next;
            const double length = beats[next] - t0;
            add(audio, t0, length, [&](double t) {
                const double env = std::min(1.0, t / 0.01) * std::exp(-t / 1.5) * 0.09 * std::min(1.0, (length - t) / 0.02);
                return env * (std::sin(kTau * root * 4 * t) + std::sin(kTau * root * 5 * t) + std::sin(kTau * root * 6 * t));
            });
            double prevCrash = 0;
            add(audio, t0, 0.6, [&](double t) {
                const double n = noise(), hp = n - prevCrash;
                prevCrash = n;
                return 0.09 * hp * std::exp(-t / 0.2);
            });
        }
        if (down)
            add(audio, t0, 0.25, [&](double t) {
                return 0.6 * std::exp(-t / 0.08) * std::sin(kTau * (50 * t + 2.0 * (1 - std::exp(-t / 0.02))));
            });
        else
            add(audio, t0, 0.18, [&](double t) { return (0.2 * noise() + 0.12 * std::sin(kTau * 190 * t)) * std::exp(-t / 0.045); });
        for (double offset : {0.0, 0.5}) {
            double prev = 0;
            add(audio, t0 + beat * offset, 0.06, [&](double t) {
                const double n = noise(), hp = n - prev;
                prev = n;
                return 0.08 * hp * std::exp(-t / 0.015);
            });
        }
        add(audio, t0, beat * 0.9, [&](double t) {
            return 0.2 * std::min(1.0, t / 0.008) * std::exp(-t / 0.25) * std::sin(kTau * root * (down ? 1.0 : 1.5) * t);
        });
    }
    for (auto& c : audio.channels)
        for (auto& v : c) v += static_cast<float>(0.002 * noise());
    return audio;
}

} // namespace synth
