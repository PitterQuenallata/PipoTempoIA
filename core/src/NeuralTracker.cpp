#include "pipo/NeuralTracker.h"

#include <algorithm>
#include <cmath>

#include "Dsp.h"

namespace pipo {
namespace {

using dsp::median;

double sigmoid(float x) { return 1.0 / (1.0 + std::exp(-static_cast<double>(x))); }

// Maximos locales (+-70 ms) con probabilidad > 0.5, fundiendo cuadros contiguos.
std::vector<double> peakFrames(const std::vector<float>& logits) {
    std::vector<double> frames;
    const auto n = static_cast<std::ptrdiff_t>(logits.size());
    double mean = 0;
    int count = 0;
    for (std::ptrdiff_t i = 0; i < n; ++i) {
        const float v = logits[static_cast<std::size_t>(i)];
        if (!(v > 0)) continue;
        bool isMax = true;
        for (auto k = std::max<std::ptrdiff_t>(0, i - 3); k <= std::min(n - 1, i + 3); ++k)
            isMax = isMax && logits[static_cast<std::size_t>(k)] <= v;
        if (!isMax) continue;
        if (count && static_cast<double>(i) - mean <= 1.0) {
            ++count;
            mean += (static_cast<double>(i) - mean) / count;
        } else {
            if (count) frames.push_back(mean);
            mean = static_cast<double>(i);
            count = 1;
        }
    }
    if (count) frames.push_back(mean);
    return frames;
}

struct Peak {
    double time, prob;
};

// Picos de beat de la red, fundiendo dobles a menos de 120 ms (queda el mas probable).
std::vector<Peak> mergedPeaks(const Activations& a) {
    std::vector<Peak> peaks;
    for (double f : peakFrames(a.beat)) {
        const auto i = static_cast<std::size_t>(std::llround(f));
        double t = f;
        if (i > 0 && i + 1 < a.beat.size()) { // interpolacion parabolica sub-cuadro
            const double l = sigmoid(a.beat[i - 1]), c = sigmoid(a.beat[i]), r = sigmoid(a.beat[i + 1]);
            const double den = l - 2 * c + r;
            if (den < 0) t = static_cast<double>(i) + std::clamp(0.5 * (l - r) / den, -0.5, 0.5);
        }
        const Peak p{t / a.fps, sigmoid(a.beat[i])};
        if (!peaks.empty() && p.time - peaks.back().time < 0.12) {
            if (p.prob > peaks.back().prob) peaks.back() = p;
        } else {
            peaks.push_back(p);
        }
    }
    return peaks;
}

// Periodo dominante de la red (moda de los intervalos, ponderada por duracion).
double dominantPeriod(const std::vector<Peak>& peaks) {
    constexpr double step = 1.0 / 32; // octavas
    std::vector<double> histogram(256, 0.0);
    const auto bin = [&](double iv) { return static_cast<int>(std::floor((std::log2(iv) + 4) / step)); };
    for (std::size_t i = 1; i < peaks.size(); ++i) {
        const double iv = peaks[i].time - peaks[i - 1].time;
        if (iv < 0.2 || iv > 2.0) continue;
        const int b = bin(iv);
        for (int k = -2; k <= 2; ++k)
            if (b + k >= 0 && b + k < 256) histogram[static_cast<std::size_t>(b + k)] += iv * (3 - std::abs(k));
    }
    const int mode = static_cast<int>(std::max_element(histogram.begin(), histogram.end()) - histogram.begin());
    std::vector<double> near;
    for (std::size_t i = 1; i < peaks.size(); ++i) {
        const double iv = peaks[i].time - peaks[i - 1].time;
        if (iv >= 0.2 && iv <= 2.0 && std::abs(bin(iv) - mode) <= 2) near.push_back(iv);
    }
    return median(near);
}

} // namespace

Peaks pickPeaks(const Activations& a) {
    Peaks result;
    for (double f : peakFrames(a.beat)) result.beats.push_back(f / a.fps);
    for (double f : peakFrames(a.downbeat)) {
        double t = f / a.fps;
        if (!result.beats.empty()) // al beat mas cercano
            t = *std::min_element(result.beats.begin(), result.beats.end(),
                                  [&](double x, double y) { return std::abs(x - t) < std::abs(y - t); });
        if (result.downbeats.empty() || result.downbeats.back() != t) result.downbeats.push_back(t);
    }
    return result;
}

BeatTrackResult decodeActivations(const Activations& a, const std::vector<float>& mono, double sampleRate,
                                  const OnsetEnvelope* onsets, const TrackOptions& options) {
    const std::size_t frames = a.beat.size();
    const auto peaks = mergedPeaks(a);
    if (peaks.size() < 4 || a.downbeat.size() != frames)
        throw Error("La red no detecta suficientes beats (audio sin pulso o demasiado corto)");

    // 1. Nivel metrico unico: el dominante de la red, o su doble/mitad mas cercano a la pista.
    double period = dominantPeriod(peaks);
    if (!(period > 0)) throw Error("La red no detecta un pulso estable");
    const auto reference = options.hintBpm ? options.hintBpm : options.octaveRef;
    if (reference) {
        const double target = 60.0 / *reference;
        period *= std::exp2(std::round(std::log2(target / period)));
    }
    while (60.0 / period > 240) period *= 2;
    while (60.0 / period < 40) period /= 2;

    // 2. Periodo local: intervalos reducidos a ese nivel (mitad de pulso, huecos).
    std::vector<std::pair<double, double>> folded; // (instante, periodo)
    for (std::size_t i = 1; i < peaks.size(); ++i) {
        const double iv = peaks[i].time - peaks[i - 1].time;
        const double ratio = iv / period;
        const double f = ratio < 0.7 ? iv * 2 : iv / std::max(1.0, std::round(ratio));
        if (std::abs(f / period - 1) < 0.2) folded.push_back({0.5 * (peaks[i].time + peaks[i - 1].time), f});
    }
    std::vector<double> local(frames, period);
    for (std::size_t block = 0; block < frames; block += 25) {
        const double t = (static_cast<double>(block) + 12) / a.fps;
        std::vector<double> near;
        for (const auto& [time, p] : folded)
            if (std::abs(time - t) <= 6) near.push_back(p);
        const double value = near.size() >= 4 ? median(near) : period;
        std::fill(local.begin() + static_cast<std::ptrdiff_t>(block),
                  local.begin() + static_cast<std::ptrdiff_t>(std::min(frames, block + 25)), value);
    }

    // 3. Programacion dinamica: activacion de la red mas un poco de onset (para colocar los
    // beats intermedios cuando la red solo marca la mitad del pulso).
    std::vector<double> prob(frames), obs(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        prob[i] = sigmoid(std::max(a.beat[i], a.downbeat[i]));
        double onset = 0;
        if (onsets) {
            const double t = static_cast<double>(i) / a.fps;
            const auto lo = static_cast<std::ptrdiff_t>((t - 0.01) / onsets->hopSeconds);
            const auto hi = static_cast<std::ptrdiff_t>((t + 0.01) / onsets->hopSeconds);
            for (auto k = std::max<std::ptrdiff_t>(0, lo);
                 k <= hi && k < static_cast<std::ptrdiff_t>(onsets->values.size()); ++k)
                onset = std::max(onset, static_cast<double>(onsets->values[static_cast<std::size_t>(k)]));
        }
        obs[i] = prob[i] + 0.2 * std::min(onset, 4.0) / 4.0;
    }
    std::vector<double> score(frames, 0.0);
    std::vector<std::ptrdiff_t> back(frames, -1);
    for (std::size_t t = 0; t < frames; ++t) {
        const double p = local[t] * a.fps;
        const auto from = static_cast<std::size_t>(std::max(1.0, std::floor(p * 0.75)));
        const auto to = static_cast<std::size_t>(std::ceil(p * 1.33));
        double best = t < to ? 0.0 : -1e18;
        std::ptrdiff_t arg = -1;
        for (std::size_t d = from; d <= to && d <= t; ++d) {
            const double x = std::log(static_cast<double>(d) / p);
            const double v = score[t - d] - 100.0 * x * x;
            if (v > best) {
                best = v;
                arg = static_cast<std::ptrdiff_t>(t - d);
            }
        }
        score[t] = obs[t] + std::max(best, -1e17);
        back[t] = arg;
    }
    const auto tail = static_cast<std::size_t>(period * a.fps) + 1;
    std::size_t end = frames - 1;
    for (std::size_t t = frames > tail ? frames - tail : 0; t < frames; ++t)
        if (score[t] > score[end]) end = t;
    std::vector<std::size_t> path;
    for (auto t = static_cast<std::ptrdiff_t>(end); t >= 0; t = back[static_cast<std::size_t>(t)])
        path.push_back(static_cast<std::size_t>(t));
    std::reverse(path.begin(), path.end());

    // 4. Instante de la red y refinado con el ataque local.
    std::unique_ptr<dsp::AttackFinder> attacks;
    if (!mono.empty()) attacks = std::make_unique<dsp::AttackFinder>(mono, sampleRate);
    float peak = 0;
    for (float v : mono) peak = std::max(peak, std::abs(v));
    const auto audible = [&](double t) {
        const auto n = static_cast<std::ptrdiff_t>(mono.size());
        const auto lo = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>((t - 0.01) * sampleRate), 0, n);
        const auto hi = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>((t + 0.08) * sampleRate), 0, n);
        for (auto k = lo; k < hi; ++k)
            if (std::abs(mono[static_cast<std::size_t>(k)]) > 0.016f * peak) return true;
        return false;
    };
    struct Item {
        double net, attack, netProb, downProb;
        bool sharp;
    };
    std::vector<Item> items;
    std::vector<double> offsets;
    for (std::size_t f : path) {
        Item it{static_cast<double>(f) / a.fps, 0, 0, 0, false};
        const Peak* nearest = nullptr;
        for (auto p = std::lower_bound(peaks.begin(), peaks.end(), it.net - 0.06,
                                       [](const Peak& x, double v) { return x.time < v; });
             p != peaks.end() && p->time <= it.net + 0.06; ++p)
            if (!nearest || p->prob > nearest->prob) nearest = &*p;
        if (nearest) it.net = nearest->time;
        for (auto k = f >= 3 ? f - 3 : 0; k <= std::min(frames - 1, f + 3); ++k) {
            it.netProb = std::max(it.netProb, prob[k]);
            it.downProb = std::max(it.downProb, sigmoid(a.downbeat[k]));
        }
        if (attacks && audible(it.net))
            it.sharp = attacks->find(it.net, 0.035, it.attack) && std::abs(it.attack - it.net) < 0.045;
        if (it.sharp && it.netProb > 0.5) offsets.push_back(it.attack - it.net);
        items.push_back(it);
    }
    // Sesgo sistematico entre la red (resolucion 20 ms) y los ataques nitidos.
    const double bias = offsets.size() >= 8 ? median(offsets) : 0.0;

    BeatTrackResult result;
    result.engine = "ai";
    result.bpm = 60.0 / period;
    result.snapBiasMs = bias * 1000;
    for (const auto& it : items) {
        Beat beat;
        const bool snap = it.sharp && std::abs(it.attack - it.net - bias) < 0.025;
        beat.time = snap ? it.attack : it.net + bias;
        beat.evidence = it.netProb;
        beat.downbeat = it.downProb;
        if (it.netProb > 0.5) beat.weight = snap ? 1.0 : 0.6;
        else if (snap) beat.weight = 0.5;
        else if (it.netProb > 0.2) beat.weight = 0.2;
        if (!result.beats.empty()) beat.time = std::max(beat.time, result.beats.back().time + 0.25 * period);
        result.beats.push_back(beat);
    }
    // Los extremos sin ninguna prueba se dejan a la extrapolacion.
    const auto empty = [](const Beat& b) { return b.weight <= 0; };
    while (!result.beats.empty() && empty(result.beats.back())) result.beats.pop_back();
    result.beats.erase(result.beats.begin(), std::find_if_not(result.beats.begin(), result.beats.end(), empty));
    for (double f : peakFrames(a.downbeat)) {
        const auto i = std::min(frames - 1, static_cast<std::size_t>(std::llround(f)));
        result.downbeats.push_back({f / a.fps + bias, sigmoid(a.downbeat[i])});
    }
    return result;
}

BeatTrackResult AiBeatTracker::track(const AudioBuffer& audio, const TrackOptions& options, const Job& job) {
    const auto activations = model_->run(audio, job.slice(0.0, 0.7));
    const auto mono = audio.mono();
    const auto onsets = computeOnsetEnvelope(mono, audio.sampleRate, job.slice(0.7, 0.8));
    auto result = decodeActivations(activations, mono, audio.sampleRate, &onsets, options);

    if (compare_ && options.compare) {
        try {
            TrackOptions other;
            other.hintBpm = options.hintBpm;
            other.octaveRef = result.bpm;
            const auto dsp = DpBeatTracker().track(audio, other, job.slice(0.8, 1.0));
            std::size_t k = 0;
            for (auto& beat : result.beats) {
                while (k + 1 < dsp.beats.size() && std::abs(dsp.beats[k + 1].time - beat.time) <= std::abs(dsp.beats[k].time - beat.time)) ++k;
                beat.agree = !dsp.beats.empty() && std::abs(dsp.beats[k].time - beat.time) <= 0.07 ? 1 : 0;
            }
        } catch (const Cancelled&) {
            throw;
        } catch (const Error&) {
            for (auto& beat : result.beats) beat.agree = 0; // el motor clasico no encuentra pulso
        }
    }
    job.report(1.0);
    return result;
}

} // namespace pipo
