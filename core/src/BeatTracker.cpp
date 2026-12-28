#include "pipo/BeatTracker.h"

#include <algorithm>
#include <cmath>

#include "Dsp.h"
#include "pipo/OnsetEnvelope.h"

namespace pipo {
namespace {

using dsp::AttackFinder;
using dsp::median;

constexpr double kMinBpm = 40.0, kMaxBpm = 240.0;

// Periodo del beat en frames (con fraccion).
double estimatePeriod(const OnsetEnvelope& env, const TrackOptions& options) {
    const auto& e = env.values;
    const std::size_t n = e.size();
    const auto lagOf = [&](double bpm) { return 60.0 / bpm / env.hopSeconds; };
    const auto minLag = static_cast<std::size_t>(lagOf(kMaxBpm));
    const auto maxLag = std::min(static_cast<std::size_t>(lagOf(kMinBpm)) + 1, n / 2);
    if (maxLag <= minLag + 2) throw Error("Audio demasiado corto para estimar el tempo");

    // Envolvente ligeramente ensanchada: tolera la deriva de tempo.
    std::vector<double> s(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        double v = e[i];
        if (i > 0) v += 0.6 * e[i - 1];
        if (i + 1 < n) v += 0.6 * e[i + 1];
        s[i] = v;
    }
    const std::size_t acSize = std::min(n / 2, 2 * maxLag + 2);
    std::vector<double> ac(acSize + 1, 0.0);
    for (std::size_t lag = minLag / 2; lag <= acSize; ++lag) {
        double sum = 0;
        for (std::size_t i = lag; i < n; ++i) sum += s[i] * s[i - lag];
        ac[lag] = sum / static_cast<double>(n - lag);
    }

    std::size_t lo = std::max<std::size_t>(minLag, 1), hi = maxLag;
    if (options.hintBpm) {
        lo = std::max(lo, static_cast<std::size_t>(lagOf(*options.hintBpm * 1.1)));
        hi = std::min(hi, static_cast<std::size_t>(lagOf(*options.hintBpm / 1.1)) + 1);
        if (hi <= lo) throw Error("La pista de BPM esta fuera del rango admitido o el audio es demasiado corto");
    }
    const auto score = [&](std::size_t lag) {
        double v = ac[lag];
        if (2 * lag + 1 <= acSize) v += 0.5 * std::max({ac[2 * lag - 1], ac[2 * lag], ac[2 * lag + 1]});
        const double octaves = std::log2(60.0 / (static_cast<double>(lag) * env.hopSeconds) / options.hintBpm.value_or(120.0));
        return v * std::exp(-0.5 * octaves * octaves / (0.9 * 0.9));
    };
    std::size_t best = lo;
    for (std::size_t lag = lo; lag <= hi && lag < acSize; ++lag)
        if (score(lag) > score(best)) best = lag;

    // Pico de la autocorrelacion junto a `best`, con interpolacion parabolica.
    const auto refine = [&](double guess) {
        auto c = static_cast<std::size_t>(std::llround(guess));
        c = std::clamp<std::size_t>(c, minLag / 2 + 2, acSize - 2);
        std::size_t p = c;
        for (std::size_t k = c - 1; k <= c + 1; ++k)
            if (ac[k] > ac[p]) p = k;
        const double a = ac[p - 1], b = ac[p], d = ac[std::min(p + 1, acSize)];
        const double den = a - 2 * b + d;
        const double off = den < 0 ? std::clamp(0.5 * (a - d) / den, -0.5, 0.5) : 0.0;
        return static_cast<double>(p) + off;
    };
    double period = refine(static_cast<double>(best));

    if (!options.hintBpm && options.octaveRef) {
        const double target = lagOf(*options.octaveRef);
        double chosen = period;
        for (double factor : {0.5, 2.0})
            if (std::abs(std::log(period * factor / target)) < std::abs(std::log(chosen / target))) chosen = period * factor;
        if (chosen != period && chosen >= static_cast<double>(minLag) && chosen <= static_cast<double>(acSize - 2))
            period = refine(chosen);
    }
    return period;
}

// Programacion dinamica de Ellis: devuelve frames de beats.
std::vector<std::size_t> trackBeats(const OnsetEnvelope& env, double period, const Job& job) {
    const std::size_t n = env.values.size();
    std::vector<double> local(n, 0.0);
    // Suavizado gaussiano estrecho (~8 ms).
    const double sigma = 0.008 / env.hopSeconds;
    const auto r = static_cast<std::ptrdiff_t>(3 * sigma) + 1;
    for (std::ptrdiff_t i = 0; i < static_cast<std::ptrdiff_t>(n); ++i) {
        double v = 0, w = 0;
        for (std::ptrdiff_t k = -r; k <= r; ++k) {
            const double g = std::exp(-0.5 * static_cast<double>(k * k) / (sigma * sigma));
            w += g;
            if (i + k >= 0 && i + k < static_cast<std::ptrdiff_t>(n)) v += g * env.values[static_cast<std::size_t>(i + k)];
        }
        local[static_cast<std::size_t>(i)] = v / w;
    }

    constexpr double tight = 150.0;
    const auto from = static_cast<std::size_t>(std::max(1.0, period * 0.5));
    const auto to = static_cast<std::size_t>(period * 2.0) + 1;
    std::vector<double> penalty(to + 1, 0.0);
    for (std::size_t d = from; d <= to; ++d) {
        const double x = std::log(static_cast<double>(d) / period);
        penalty[d] = tight * x * x;
    }

    std::vector<double> score(n, 0.0);
    std::vector<std::ptrdiff_t> back(n, -1);
    for (std::size_t t = 0; t < n; ++t) {
        double best = 0; // empezar una cadena nueva vale 0
        std::ptrdiff_t arg = -1;
        for (std::size_t d = from; d <= to && d <= t; ++d) {
            const double v = score[t - d] - penalty[d];
            if (v > best) {
                best = v;
                arg = static_cast<std::ptrdiff_t>(t - d);
            }
        }
        score[t] = local[t] + best;
        back[t] = arg;
        if (t % 4096 == 0) job.check();
    }

    const std::size_t tail = static_cast<std::size_t>(period) + 1;
    std::size_t end = n - 1;
    for (std::size_t t = n > tail ? n - tail : 0; t < n; ++t)
        if (score[t] > score[end]) end = t;

    std::vector<std::size_t> beats;
    for (auto t = static_cast<std::ptrdiff_t>(end); t >= 0; t = back[static_cast<std::size_t>(t)])
        beats.push_back(static_cast<std::size_t>(t));
    std::reverse(beats.begin(), beats.end());
    return beats;
}

} // namespace

BeatTrackResult DpBeatTracker::track(const AudioBuffer& audio, const TrackOptions& options, const Job& job) {
    const auto mono = audio.mono();
    const auto env = computeOnsetEnvelope(mono, audio.sampleRate, job.slice(0.0, 0.6));
    const double period = estimatePeriod(env, options);
    job.report(0.75);
    const auto frames = trackBeats(env, period, job.slice(0.75, 0.9));

    const AttackFinder attacks(mono, audio.sampleRate);
    const auto& e = env.values;
    const auto radius = static_cast<std::ptrdiff_t>(0.02 / env.hopSeconds);

    struct Candidate {
        double coarse, fine, strength;
        bool sharp;
    };
    std::vector<Candidate> cands;
    for (std::size_t f : frames) {
        const auto n = static_cast<std::ptrdiff_t>(e.size());
        auto p = static_cast<std::ptrdiff_t>(f);
        for (auto k = std::max<std::ptrdiff_t>(0, static_cast<std::ptrdiff_t>(f) - radius);
             k <= std::min(n - 1, static_cast<std::ptrdiff_t>(f) + radius); ++k)
            if (e[static_cast<std::size_t>(k)] > e[static_cast<std::size_t>(p)]) p = k;
        double off = 0;
        if (p > 0 && p + 1 < n) {
            const double a = e[static_cast<std::size_t>(p - 1)], b = e[static_cast<std::size_t>(p)], c = e[static_cast<std::size_t>(p + 1)];
            const double den = a - 2 * b + c;
            if (den < 0) off = std::clamp(0.5 * (a - c) / den, -0.5, 0.5);
        }
        Candidate cand;
        cand.coarse = (static_cast<double>(p) + off) * env.hopSeconds;
        cand.strength = e[static_cast<std::size_t>(p)];
        // El flujo se adelanta al ataque (hasta media ventana): buscar tambien despues.
        cand.sharp = attacks.find(cand.coarse + 0.008, 0.025, cand.fine);
        cands.push_back(cand);
    }

    // Sesgo sistematico del flujo respecto a los ataques nitidos, para los blandos.
    std::vector<double> offsets;
    for (const auto& c : cands)
        if (c.sharp) offsets.push_back(c.fine - c.coarse);
    const double bias = offsets.empty() ? 0.008 : median(offsets);

    float peak = 0;
    for (float v : mono) peak = std::max(peak, std::abs(v));
    // Puerta de ruido: un onset por debajo de -36 dB respecto al pico no cuenta como beat.
    const auto audible = [&](double t) {
        const auto n = static_cast<std::ptrdiff_t>(mono.size());
        const auto a = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>((t - 0.01) * audio.sampleRate), 0, n);
        const auto b = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>((t + 0.08) * audio.sampleRate), 0, n);
        for (auto k = a; k < b; ++k)
            if (std::abs(mono[static_cast<std::size_t>(k)]) > 0.016f * peak) return true;
        return false;
    };

    BeatTrackResult result;
    result.engine = "dsp";
    result.bpm = 60.0 / (period * env.hopSeconds);
    for (std::size_t i = 0; i < cands.size(); ++i) {
        const auto& c = cands[i];
        // Fuerza tipica de los beats vecinos (+-8): una intro suave se compara consigo
        // misma, no con el resto de la cancion.
        std::vector<double> near;
        for (std::size_t k = i > 8 ? i - 8 : 0; k < std::min(cands.size(), i + 9); ++k) near.push_back(cands[k].strength);
        const double rel = c.strength / std::max(median(near), 1e-9);

        Beat beat;
        const bool sharp = c.sharp && std::abs(c.fine - c.coarse - bias) < 0.02;
        beat.time = sharp ? c.fine : c.coarse + bias;
        if (c.strength > 0.25 && rel > 0.3 && audible(beat.time)) beat.weight = std::min(1.0, rel) * (sharp ? 1.0 : 0.3);
        beat.evidence = beat.weight;
        result.beats.push_back(beat);
    }
    job.report(1.0);
    return result;
}

} // namespace pipo
