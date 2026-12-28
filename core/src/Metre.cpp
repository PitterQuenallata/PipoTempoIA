#include "pipo/Metre.h"

#include <algorithm>
#include <cmath>

#include "Dsp.h"
#include "pipo/Bars.h"
#include "pipo/OnsetEnvelope.h"

namespace pipo {

Accents measureAccents(const AudioBuffer& audio, const std::vector<double>& times, const Job& job) {
    Accents out;
    const auto mono = audio.mono();
    const auto env = computeOnsetEnvelope(mono, audio.sampleRate, job);
    const double sr = audio.sampleRate;
    // Grave (bombo y bajo): paso bajo de un polo a 150 Hz, energia acumulada.
    std::vector<double> low(mono.size() + 1, 0.0);
    const double a = 1 - std::exp(-2 * dsp::kPi * 150 / sr);
    double y = 0;
    for (std::size_t i = 0; i < mono.size(); ++i) {
        y += a * (mono[i] - y);
        low[i + 1] = low[i] + y * y;
    }
    const auto sample = [&](double t) {
        return static_cast<std::size_t>(std::clamp(t * sr, 0.0, static_cast<double>(mono.size())));
    };
    const auto onset = [&](double t, double radius) {
        double best = 0;
        const auto from = static_cast<std::ptrdiff_t>((t - radius) / env.hopSeconds);
        const auto to = static_cast<std::ptrdiff_t>((t + radius) / env.hopSeconds);
        for (auto k = std::max<std::ptrdiff_t>(0, from); k <= to && k < static_cast<std::ptrdiff_t>(env.values.size()); ++k)
            best = std::max(best, static_cast<double>(env.values[static_cast<std::size_t>(k)]));
        return best;
    };
    std::vector<double> bass;
    for (double t : times) {
        const auto from = sample(t - 0.01), to = sample(t + 0.09);
        bass.push_back(to > from ? std::sqrt((low[to] - low[from]) / static_cast<double>(to - from)) : 0.0);
    }
    const double typical = std::max(1e-9, dsp::median(bass));
    double on = 0, half = 0, third = 0;
    for (std::size_t i = 0; i < times.size(); ++i) {
        const double here = onset(times[i], 0.03);
        out.strength.push_back(std::min(here, 8.0) / 4 + std::min(bass[i] / typical, 3.0));
        if (i + 1 >= times.size()) continue;
        const double period = times[i + 1] - times[i];
        on += here;
        half += onset(times[i] + period / 2, period * 0.05);
        third += 0.5 * (onset(times[i] + period / 3, period * 0.05) + onset(times[i] + 2 * period / 3, period * 0.05));
    }
    out.ternary = third > 1.4 * half && third > 0.15 * on;
    return out;
}

const char* metreName(Metre m) {
    switch (m) {
        case Metre::fourFour: return "4/4";
        case Metre::threeFour: return "3/4";
        case Metre::twoFour: return "2/4";
        case Metre::sixEight: return "6/8";
        case Metre::none: break;
    }
    return "";
}

void applyMetre(MetreEstimate& e, Metre chosen) {
    const int tracked = e.beatsPerBar;
    e.metre = chosen;
    e.quartersPerBeat = 1;
    switch (chosen) {
        case Metre::fourFour: e.beatsPerBar = 4; break;
        case Metre::twoFour: e.beatsPerBar = 2; break;
        case Metre::threeFour:
            e.beatsPerBar = tracked == 6 ? 6 : 3; // pulsos de corchea
            if (tracked == 6) e.quartersPerBeat = 0.5;
            break;
        case Metre::sixEight:
            // Pulso de negra con puntillo (dos por compas) o de corchea (seis).
            e.beatsPerBar = tracked == 6 || (!e.ternaryBeat && tracked == 3) ? 6 : 2;
            e.quartersPerBeat = e.beatsPerBar == 6 ? 0.5 : 1.5;
            break;
        case Metre::none: break;
    }
}

MetreEstimate estimateMetre(const std::vector<double>& downbeat, const Accents& accents) {
    MetreEstimate e;
    e.ternaryBeat = accents.ternary;
    const auto& s = accents.strength;
    int n = 4, phase = 0;
    double confidence = 0;
    // Media del acento en los pulsos fase, fase+paso, fase+2 paso...
    const auto at = [&](int from, int step) {
        double sum = 0;
        int count = 0;
        for (auto i = static_cast<std::size_t>(from); i < s.size(); i += static_cast<std::size_t>(step), ++count) sum += s[i];
        return count ? sum / count : 0.0;
    };
    if (!downbeat.empty()) {
        const auto bars = estimateBars(downbeat);
        n = bars.beatsPerBar;
        phase = bars.phase;
        confidence = bars.confidence;
    } else if (!s.empty()) {
        // Sin primeros tiempos: el periodo cuyo acento destaca mas (preferencia por 4).
        const double mean = std::max(1e-9, at(0, 1));
        double best = 0;
        for (const auto& [length, prior] : {std::pair{4, 1.0}, std::pair{3, 0.95}, std::pair{2, 0.8}, std::pair{6, 0.8}})
            for (int p = 0; p < length; ++p) {
                const double contrast = (at(p, length) / mean - 1) * prior;
                if (contrast > best) best = contrast, n = length, phase = p;
            }
        confidence = std::min(0.5, best);
    }
    // Parsimonia: si un compas que divide al elegido explica los primeros tiempos sin compases
    // raros, se prefiere, salvo que los acentos apoyen claramente el largo. El 4 es un compas
    // corriente y su tercer tiempo suele ir acentuado: basta con que sea mas flojo que el primero.
    // Un 6 de tiempos sueltos no lo es: basta con que su mitad suene como un primer tiempo.
    int longer = 0, half = 0; // `half`: se mantiene el compas largo, pero el corto esta cerca
    if (!downbeat.empty() && !s.empty()) {
        std::vector<int> gaps;
        for (std::size_t i = 0, last = 0, seen = 0; i < downbeat.size(); ++i) {
            if (downbeat[i] <= 0.5) continue;
            if (seen++) gaps.push_back(static_cast<int>(i - last));
            last = i;
        }
        const auto position = estimateBars(downbeat, n).position;
        for (int d = 2; d < n && !longer; ++d) {
            if (n % d != 0) continue;
            int fit = 0, odd = 0; // huecos que caben en d; y de ellos, los que no caben en n
            for (int gap : gaps) {
                if (gap % d != 0) continue;
                ++fit;
                odd += gap % n != 0;
            }
            // Un medio compas suelto es un compas raro; hace falta que se repita.
            if (fit < 0.95 * static_cast<double>(gaps.size()) || odd < 2 || odd < 0.1 * static_cast<double>(gaps.size()))
                continue;
            double first = 0, middle = 0, other = 0;
            int firsts = 0, middles = 0, others = 0;
            for (std::size_t i = 0; i < s.size() && i < position.size(); ++i) {
                if (position[i] == 0) first += s[i], ++firsts;
                else if (position[i] % d == 0) middle += s[i], ++middles;
                else other += s[i], ++others;
            }
            if (firsts && middles && others) {
                first /= firsts, middle /= middles, other /= others;
                if (n == 4 ? middle < 0.9 * first : middle <= 1.05 * other) {
                    if (n == 4) half = d;
                    continue;
                }
            }
            longer = n;
            const auto bars = estimateBars(downbeat, d);
            n = d;
            phase = bars.phase;
            confidence = bars.confidence;
        }
    }
    e.beatsPerBar = n;
    e.confidence = confidence;
    const auto set = [&](Metre m, Metre other, bool close, double quarters) {
        e.metre = m;
        e.alternative = close ? other : Metre::none;
        e.ambiguous = close;
        e.quartersPerBeat = quarters;
        if (close) e.confidence = std::min(e.confidence, 0.5);
    };
    if (n == 3) {
        set(Metre::threeFour, Metre::sixEight, false, 1);
    } else if (n == 2) {
        if (accents.ternary) {
            set(Metre::sixEight, Metre::twoFour, false, 1.5);
        } else {
            // Si un primer tiempo si y otro no pesa mas, puede ser un 4/4.
            const double a = at(phase, 4), b = at((phase + 2) % 4, 4);
            set(Metre::twoFour, Metre::fourFour, std::abs(a - b) > 0.08 * std::max({a, b, 1e-9}), 1);
        }
    } else if (n == 6) {
        const double three = at((phase + 3) % 6, 6), two = 0.5 * (at((phase + 2) % 6, 6) + at((phase + 4) % 6, 6));
        const double rest = 0.5 * two + 0.25 * (at((phase + 1) % 6, 6) + at((phase + 5) % 6, 6));
        // Para decir 6/8 hace falta ver los dos grupos de tres.
        if (two > 1.08 * three) set(Metre::threeFour, Metre::sixEight, false, 0.5);
        else if (three > 1.08 * two && three > 1.08 * rest) set(Metre::sixEight, Metre::threeFour, three < 1.15 * two, 0.5);
        else set(Metre::threeFour, Metre::sixEight, true, 0.5);
    } else {
        // 4 (u 8): si el pulso 3 pesa casi como el 1 podria ser 2/4.
        bool close = false;
        if (n == 4 && !s.empty()) {
            const double one = at(phase, 4), third = at((phase + 2) % 4, 4);
            double p = 0;
            int count = 0;
            for (auto i = static_cast<std::size_t>((phase + 2) % 4); i < downbeat.size(); i += 4, ++count) p += downbeat[i];
            close = third > 0.97 * one && count && p / count > 0.3;
        }
        set(Metre::fourFour, Metre::twoFour, close || n != 4, 1);
    }
    if (half == 2 && e.metre == Metre::fourFour) set(e.metre, Metre::twoFour, true, 1);
    if (longer) { // los primeros tiempos tambien marcan a veces el compas largo: se ensena
        const auto other = longer == 4 ? Metre::fourFour : longer == 6 ? Metre::sixEight : Metre::none;
        if (other != Metre::none && other != e.metre) set(e.metre, other, true, e.quartersPerBeat);
    }
    return e;
}

} // namespace pipo
