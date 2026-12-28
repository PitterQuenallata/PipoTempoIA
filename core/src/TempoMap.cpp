#include "pipo/TempoMap.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "pipo/Common.h"

namespace pipo {
namespace {

// Resuelve (diag(w) + lambda * D' diag(v) D) x = diag(w) y, D = segunda diferencia.
// Matriz pentadiagonal simetrica definida positiva: Cholesky en banda, O(n).
std::vector<double> solveSmoothing(const std::vector<double>& y, const std::vector<double>& w,
                                   const std::vector<double>& v, double lambda) {
    const std::size_t n = y.size();
    std::vector<double> d0(n), d1(n, 0.0), d2(n, 0.0), rhs(n);
    for (std::size_t i = 0; i < n; ++i) {
        d0[i] = w[i] + 1e-9;
        rhs[i] = w[i] * y[i];
    }
    constexpr double c[3] = {1.0, -2.0, 1.0};
    for (std::size_t r = 0; r + 2 < n; ++r) {
        const double l = lambda * v[r];
        for (std::size_t i = 0; i < 3; ++i) d0[r + i] += l * c[i] * c[i];
        d1[r] += l * c[0] * c[1];
        d1[r + 1] += l * c[1] * c[2];
        d2[r] += l * c[0] * c[2];
    }
    // L con diagonales l0, l1 (i+1,i), l2 (i+2,i).
    std::vector<double> l0(n), l1(n, 0.0), l2(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        double s = d0[i];
        if (i >= 1) s -= l1[i - 1] * l1[i - 1];
        if (i >= 2) s -= l2[i - 2] * l2[i - 2];
        l0[i] = std::sqrt(std::max(s, 1e-12));
        if (i + 1 < n) l1[i] = (d1[i] - (i >= 1 ? l2[i - 1] * l1[i - 1] : 0.0)) / l0[i];
        if (i + 2 < n) l2[i] = d2[i] / l0[i];
    }
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i)
        x[i] = (rhs[i] - (i >= 1 ? l1[i - 1] * x[i - 1] : 0.0) - (i >= 2 ? l2[i - 2] * x[i - 2] : 0.0)) / l0[i];
    for (std::size_t i = n; i-- > 0;)
        x[i] = (x[i] - (i + 1 < n ? l1[i] * x[i + 1] : 0.0) - (i + 2 < n ? l2[i] * x[i + 2] : 0.0)) / l0[i];
    return x;
}

double median(std::vector<double> v) {
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

// Peso de la penalizacion de curvatura: 1 en todas partes salvo en los saltos de tempo
// sostenidos, donde se libera para que el mapa pueda hacer un codo. Un salto exige que las
// rectas ajustadas a los 12 beats anteriores y posteriores difieran en mas de un 2 % del
// periodo y en mas de 5 veces su error estandar: el jitter suelto del detector no lo cumple.
std::vector<double> penaltyWeights(const std::vector<double>& y, const std::vector<double>& w, double period) {
    constexpr std::size_t side = 12;
    const std::size_t n = y.size();
    std::vector<double> v(n, 1.0), score(n, 0.0);

    // Pendiente (con el periodo ya restado) y su varianza, descartando atipicos una vez.
    const auto line = [&](std::size_t from, double& slope, double& variance) {
        double limit = std::numeric_limits<double>::infinity(), offset = 0;
        for (int pass = 0; pass < 2; ++pass) {
            double s = 0, sx = 0, sxx = 0, sxy = 0, a = 0; // sumas ponderadas
            int count = 0;
            std::vector<double> res;
            for (std::size_t i = from; i <= from + side; ++i) {
                if (w[i] <= 0) continue;
                const double x = static_cast<double>(i - from);
                if (pass == 1 && std::abs(y[i] - (offset + slope * x)) > limit) continue;
                s += w[i];
                sx += w[i] * x;
                a += w[i] * y[i];
                sxx += w[i] * x * x;
                sxy += w[i] * x * y[i];
                ++count;
            }
            const double det = s * sxx - sx * sx;
            if (count < 7 || det <= 0) return false;
            slope = (s * sxy - sx * a) / det;
            offset = (a - slope * sx) / s;
            double sq = 0;
            for (std::size_t i = from; i <= from + side; ++i) {
                if (w[i] <= 0) continue;
                const double r = y[i] - (offset + slope * static_cast<double>(i - from));
                res.push_back(std::abs(r));
                if (std::abs(r) <= limit) sq += w[i] * r * r;
            }
            variance = std::max(sq / s, 1e-6) * s / det;
            limit = std::max(0.01, 3 * median(res));
        }
        return true;
    };

    for (std::size_t k = side; k + side < n; ++k) {
        double left = 0, right = 0, vl = 0, vr = 0;
        if (!line(k - side, left, vl) || !line(k, right, vr)) continue;
        const double jump = std::abs(right - left), z = jump / std::sqrt(vl + vr);
        if (jump > 0.02 * period && z > 5) score[k] = z;
    }
    for (std::size_t k = side; k + side < n; ++k) {
        if (score[k] <= 0) continue;
        const auto first = score.begin() + static_cast<std::ptrdiff_t>(k - side / 2);
        if (std::max_element(first, first + side + 1) == first + side / 2) v[k - 1] = 0.01;
    }
    return v;
}

} // namespace

TempoMap TempoMap::fit(const std::vector<Beat>& beats, double tightness) {
    const std::size_t n = beats.size();
    std::vector<std::size_t> used;
    for (std::size_t i = 0; i < n; ++i)
        if (beats[i].weight > 0) used.push_back(i);
    if (used.size() < 4) throw Error("No se han detectado suficientes beats (audio sin pulso o demasiado corto)");

    // Ajustar residuos respecto a una rejilla regular (mejor condicionado).
    std::vector<double> periods;
    for (std::size_t k = 1; k < used.size(); ++k)
        periods.push_back((beats[used[k]].time - beats[used[k - 1]].time) / static_cast<double>(used[k] - used[k - 1]));
    const double period = median(periods);
    const double origin = beats[used.front()].time - static_cast<double>(used.front()) * period;

    std::vector<double> y(n, 0.0), w0(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        y[i] = beats[i].time - origin - static_cast<double>(i) * period;
        w0[i] = beats[i].weight;
    }

    const double lambda = std::pow(10.0, 3.0 - 4.0 * std::clamp(tightness, 0.0, 1.0));
    std::vector<double> w = w0, x;
    const auto v = penaltyWeights(y, w0, period);
    for (int iteration = 0; iteration < 12; ++iteration) {
        x = solveSmoothing(y, w, v, lambda);

        std::vector<double> res;
        for (std::size_t i : used) res.push_back(std::abs(y[i] - x[i]));
        const double scale = std::max(0.006, 2.5 * median(res));
        for (std::size_t i : used) {
            const double r = std::abs(y[i] - x[i]);
            // Huber; los muy alejados (onset equivocado) se descartan tras converger un poco.
            w[i] = w0[i] * (r <= scale ? 1.0 : (iteration >= 4 && r > 5 * scale ? 0.0 : scale / r));
        }
    }

    std::vector<double> times(n);
    for (std::size_t i = 0; i < n; ++i) {
        times[i] = origin + static_cast<double>(i) * period + x[i];
        if (i > 0) times[i] = std::max(times[i], times[i - 1] + 0.25 * period);
    }
    return fromBeatTimes(std::move(times));
}

TempoMap TempoMap::fromBeatTimes(std::vector<double> times) {
    if (times.size() < 2) throw Error("Un mapa de tempo necesita al menos dos beats");
    for (std::size_t i = 1; i < times.size(); ++i)
        if (!(times[i] > times[i - 1])) throw Error("Los tiempos de beat deben ser crecientes");
    TempoMap map;
    const std::size_t span = std::min<std::size_t>(8, times.size() - 1);
    map.headPeriod_ = (times[span] - times[0]) / static_cast<double>(span);
    map.tailPeriod_ = (times.back() - times[times.size() - 1 - span]) / static_cast<double>(span);
    map.times_ = std::move(times);
    return map;
}

TempoMap TempoMap::bent(std::vector<std::pair<double, double>> knots) const {
    TempoMap map = *this;
    map.bend_ = std::move(knots);
    map.bentTimes_ = map.times_;
    for (std::size_t i = 0; i < map.times_.size(); ++i) map.bentTimes_[i] += map.offsetAt(static_cast<double>(i));
    return map;
}

double TempoMap::offsetAt(double beat) const {
    if (bend_.empty() || beat <= bend_.front().first || beat >= bend_.back().first) return 0;
    const auto it = std::upper_bound(bend_.begin(), bend_.end(), beat,
                                     [](double x, const std::pair<double, double>& k) { return x < k.first; });
    const auto& b = *it;
    const auto& a = *(it - 1);
    return a.second + (b.second - a.second) * (beat - a.first) / (b.first - a.first);
}

double TempoMap::timeAt(double beat) const {
    return bend_.empty() ? straightTimeAt(beat) : straightTimeAt(beat) + offsetAt(beat);
}

double TempoMap::straightTimeAt(double beat) const {
    const auto last = static_cast<double>(times_.size() - 1);
    if (beat <= 0) return times_.front() + beat * headPeriod_;
    if (beat >= last) return times_.back() + (beat - last) * tailPeriod_;
    const auto i = static_cast<std::size_t>(beat);
    return times_[i] + (beat - static_cast<double>(i)) * (times_[i + 1] - times_[i]);
}

double TempoMap::beatAt(double time) const {
    if (!bend_.empty() && time > timeAt(bend_.front().first) && time < timeAt(bend_.back().first)) {
        double low = bend_.front().first, high = bend_.back().first;
        for (int i = 0; i < 60; ++i) {
            const double middle = 0.5 * (low + high);
            (timeAt(middle) < time ? low : high) = middle;
        }
        return 0.5 * (low + high);
    }
    if (time <= times_.front()) return (time - times_.front()) / headPeriod_;
    if (time >= times_.back()) return static_cast<double>(times_.size() - 1) + (time - times_.back()) / tailPeriod_;
    const auto it = std::upper_bound(times_.begin(), times_.end(), time);
    const auto i = static_cast<std::size_t>(it - times_.begin()) - 1;
    return static_cast<double>(i) + (time - times_[i]) / (times_[i + 1] - times_[i]);
}

} // namespace pipo
