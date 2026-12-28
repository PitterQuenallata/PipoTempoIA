#include "pipo/Bars.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace pipo {
namespace {

// Viterbi sobre la posicion dentro del compas. Un compas corto o largo cuesta `irregular`.
double decode(const std::vector<double>& q, int length, std::vector<int>& path) {
    constexpr double irregular = -6.0;
    const std::size_t n = q.size();
    const auto size = static_cast<std::size_t>(length);
    const auto emit = [&](std::size_t beat, std::size_t pos) {
        const double p = std::clamp(q[beat], 0.02, 0.98);
        return std::log(pos == 0 ? p : 1 - p);
    };
    std::vector<double> score(size), next(size);
    std::vector<std::vector<int>> back(n, std::vector<int>(size, 0));
    for (std::size_t s = 0; s < size; ++s) score[s] = emit(0, s);
    for (std::size_t t = 1; t < n; ++t) {
        std::size_t any = 0;
        for (std::size_t s = 1; s < size; ++s)
            if (score[s] > score[any]) any = s;
        for (std::size_t s = 0; s < size; ++s) {
            std::size_t from = (s + size - 1) % size;
            double best = score[from];
            if (s == 0 && score[any] + irregular > best) { // compas corto
                best = score[any] + irregular;
                from = any;
            }
            if (s == size - 1 && score[s] + irregular > best) { // compas largo
                best = score[s] + irregular;
                from = s;
            }
            next[s] = best + emit(t, s);
            back[t][s] = static_cast<int>(from);
        }
        score.swap(next);
    }
    auto s = static_cast<std::size_t>(std::max_element(score.begin(), score.end()) - score.begin());
    const double total = score[s];
    path.assign(n, 0);
    for (std::size_t t = n; t-- > 0;) {
        path[t] = static_cast<int>(s);
        s = static_cast<std::size_t>(back[t][s]);
    }
    return total;
}

} // namespace

BarEstimate estimateBars(const std::vector<double>& downbeat, int forcedBeatsPerBar) {
    BarEstimate result;
    result.beatsPerBar = forcedBeatsPerBar > 0 ? forcedBeatsPerBar : 4;
    if (downbeat.empty()) return result;

    double best = -std::numeric_limits<double>::infinity();
    // Preferencia a priori (una sola vez, no por beat) para desempatar.
    const std::pair<int, double> candidates[] = {{4, 0.0},  {3, -1.0}, {6, -2.0}, {2, -3.0},
                                                 {8, -2.0}, {5, -5.0}, {7, -5.0}, {12, -5.0}};
    for (const auto& [length, prior] : candidates) {
        if (forcedBeatsPerBar > 0 && length != 4) continue;
        const int n = forcedBeatsPerBar > 0 ? forcedBeatsPerBar : length;
        std::vector<int> path;
        const double score = decode(downbeat, n, path) + prior;
        if (score > best) {
            best = score;
            result.beatsPerBar = n;
            result.position = std::move(path);
        }
    }

    // Fase mayoritaria: la rejilla de salida tiene compases de longitud fija.
    const auto size = static_cast<std::size_t>(result.beatsPerBar);
    std::vector<double> votes(size, 0.0);
    for (std::size_t i = 0; i < downbeat.size(); ++i)
        if (result.position[i] == 0) votes[i % size] += downbeat[i];
    result.phase = static_cast<int>(std::max_element(votes.begin(), votes.end()) - votes.begin());

    int detected = 0, onLine = 0, lines = 0, confirmed = 0;
    for (std::size_t i = 0; i < downbeat.size(); ++i) {
        const bool line = static_cast<int>(i % size) == result.phase;
        const bool down = downbeat[i] > 0.5;
        detected += down;
        lines += line;
        onLine += line && down;
        confirmed += line && down;
    }
    if (detected > 0 && lines > 0)
        result.confidence = std::sqrt(static_cast<double>(onLine) / detected * static_cast<double>(confirmed) / lines);
    return result;
}

} // namespace pipo
