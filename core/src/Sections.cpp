#include "pipo/Sections.h"

#include <algorithm>
#include <cmath>

#include "Dsp.h"

namespace pipo {
namespace {

struct Interval {
    double from, to;     // segundos (primeros tiempos fiables)
    double x0, x1;       // los mismos en pulsos contados
    double seconds() const { return to - from; }
    double counted() const { return x1 - x0; }
};

constexpr double kOff = 0.35;    // pulsos: a partir de aqui el conteo no cuadra
constexpr double kEven = 0.04;   // dos compases seguidos al mismo tempo
constexpr double kStray = 0.05;  // compas que se aparta de los que hay mas alla
constexpr int kGrow = 8;         // compases que puede crecer un pasaje por cada lado
constexpr double kMinRatio = 0.7, kMaxRatio = 1.43; // -30 % / +43 % de duracion

int barsIn(const Interval& v, int n) { return std::max(1, static_cast<int>(std::lround(v.counted() / n))); }
bool clean(const Interval& v, int n) { return std::abs(v.counted() - barsIn(v, n) * n) < kOff; }

} // namespace

void followBeats(Analysis& a, const std::vector<std::pair<int, int>>& ranges) {
    if (ranges.empty()) return;
    constexpr int full = 4, reach = 4; // el suavizado redondea las esquinas tambien un poco mas alla
    const auto& beats = a.tracking.beats;
    const auto smooth = a.map.beatTimes();
    const int count = static_cast<int>(std::min(beats.size(), smooth.size()));
    std::vector<double> share(static_cast<std::size_t>(count), 0.0);
    for (const auto& [from, to] : ranges)
        for (int i = std::max(0, from - full - reach); i < std::min(count, to + full + reach + 1); ++i) {
            const int away = std::max(0, (i < from ? from - i : i > to ? i - to : 0) - full);
            auto& s = share[static_cast<std::size_t>(i)];
            s = std::max(s, 1.0 - static_cast<double>(away) / (reach + 1));
        }
    auto times = smooth;
    for (int i = 0; i < count; ++i) {
        const auto u = static_cast<std::size_t>(i);
        times[u] = smooth[u] + share[u] * (beats[u].time - smooth[u]);
        if (i > 0) times[u] = std::max(times[u], times[u - 1] + 1e-3);
    }
    a.map = TempoMap::fromBeatTimes(std::move(times));
}

Anchoring anchorBars(Analysis& a, int n, const std::vector<bool>& locked) {
    Anchoring out;
    const auto& beats = a.tracking.beats;
    if (n < 2 || beats.size() < static_cast<std::size_t>(4 * n)) return out;
    std::vector<double> raw;
    for (const auto& b : beats) raw.push_back(b.time);
    const auto counter = TempoMap::fromBeatTimes(raw);

    std::vector<double> downs;
    for (const auto& d : a.tracking.downbeats)
        if (d.probability >= 0.5) downs.push_back(d.time);
    if (a.tracking.downbeats.empty())
        for (const auto& b : beats)
            if (b.downbeat > 0.5) downs.push_back(b.time);
    std::vector<Interval> all;
    for (std::size_t i = 0, last = 0; i < downs.size(); ++i) {
        if (i == 0 || downs[i] - downs[last] < 0.3) continue;
        all.push_back({downs[last], downs[i], counter.beatAt(downs[last]), counter.beatAt(downs[i])});
        last = i;
    }
    const int size = static_cast<int>(all.size());
    if (size < 5) return out;
    const auto bar = [&](int k) { return all[static_cast<std::size_t>(k)].seconds() / barsIn(all[static_cast<std::size_t>(k)], n); };

    // Compases "firmes": el conteo cuadra y un vecino va al mismo tempo.
    std::vector<bool> solid(static_cast<std::size_t>(size), false);
    for (int k = 0; k < size; ++k) {
        if (!clean(all[static_cast<std::size_t>(k)], n)) continue;
        for (int j : {k - 1, k + 1})
            if (j >= 0 && j < size && clean(all[static_cast<std::size_t>(j)], n) && std::abs(bar(k) / bar(j) - 1) < kEven)
                solid[static_cast<std::size_t>(k)] = true;
    }
    // Duracion de un compas a un lado de un tramo (0: no hay compases firmes).
    const auto reference = [&](int from, int step) {
        std::vector<double> found;
        for (int k = from; k >= 0 && k < size && found.size() < 4; k += step)
            if (solid[static_cast<std::size_t>(k)]) found.push_back(bar(k));
        return dsp::median(found);
    };

    // Puntos de corte: cada grupo es [instantes, pulsos que caben entre cada dos].
    struct Group {
        std::vector<double> times;
        std::vector<int> beats;
        Recount::Kind kind = Recount::Kind::slip;
    };
    std::vector<Group> groups;
    for (int p = 0; p < size;) {
        if (solid[static_cast<std::size_t>(p)]) {
            ++p;
            continue;
        }
        int q = p;
        bool dirty = false;
        for (; q < size && !solid[static_cast<std::size_t>(q)]; ++q) dirty = dirty || !clean(all[static_cast<std::size_t>(q)], n);
        // El pasaje sigue mientras los compases de al lado no vayan como los que hay mas alla: dos compases
        // lentos seguidos cuadran entre si, pero siguen siendo parte del mismo frenazo.
        const auto strays = [&](int k, int step) {
            const double beyond = reference(k + step, step);
            return beyond > 0 && std::abs(bar(k) / beyond - 1) > kStray;
        };
        if (dirty) {
            for (int i = 0; dirty && i < kGrow && q < size && strays(q, 1); ++i) ++q;
            for (int i = 0; i < kGrow && p > 0 && strays(p - 1, -1); ++i) --p;
        }
        double left = reference(p - 1, -1), right = reference(q, 1);
        if (left <= 0) left = right;
        if (right <= 0) right = left;
        std::vector<Interval> run(all.begin() + p, all.begin() + q);
        p = q;
        if (!dirty || left <= 0) continue;

        // Un primer tiempo de mas parte un compas en dos trozos cortos: se vuelven a juntar.
        const double shortest = std::min(left, right), longest = std::max(left, right);
        for (std::size_t k = 0; k + 1 < run.size();) {
            if (run[k].seconds() < kMinRatio * shortest && run[k].seconds() + run[k + 1].seconds() < 1.2 * longest) {
                run[k].to = run[k + 1].to;
                run[k].x1 = run[k + 1].x1;
                run.erase(run.begin() + static_cast<std::ptrdiff_t>(k + 1));
            } else {
                ++k;
            }
        }
        const std::size_t len = run.size();
        std::vector<double> reference_(len);
        std::vector<int> bars(len);
        std::vector<double> ratio(len);
        for (std::size_t k = 0; k < len; ++k) {
            double best = 1e9;
            for (double r : {left, right, std::sqrt(left * right)}) {
                const int m = std::max(1, static_cast<int>(std::lround(run[k].seconds() / r)));
                const double x = run[k].seconds() / (m * r);
                if (std::abs(std::log(x)) < best) best = std::abs(std::log(x)), reference_[k] = r, bars[k] = m, ratio[k] = x;
            }
        }
        // Compas de verdad corto o largo: salto brusco de pulsos enteros entre vecinos normales.
        std::vector<bool> irregular(len, false);
        for (std::size_t k = 0; k < len; ++k) {
            const double u = run[k].seconds() * n / reference_[k];
            const auto whole = std::llround(u);
            if (whole < 1 || whole % n == 0 || std::abs(u - static_cast<double>(whole)) >= 0.2 ||
                std::abs(run[k].counted() - static_cast<double>(whole)) >= kOff)
                continue;
            const auto normal = [&](std::size_t j) { return std::abs(ratio[j] - 1) < 0.05; };
            irregular[k] = (k == 0 || normal(k - 1)) && (k + 1 >= len || normal(k + 1));
        }
        for (std::size_t k = 0; k < len;) {
            if (irregular[k]) {
                ++k;
                continue;
            }
            std::size_t end = k;
            bool needed = false, plausible = true;
            double seconds = 0, counted = 0;
            for (; end < len && !irregular[end]; ++end) {
                needed = needed || std::abs(run[end].counted() - bars[end] * n) >= kOff;
                plausible = plausible && ratio[end] >= kMinRatio && ratio[end] <= kMaxRatio;
                seconds += run[end].seconds();
                counted += run[end].counted();
            }
            Group g;
            g.times.push_back(run[k].from);
            if (needed && plausible) {
                for (std::size_t j = k; j < end; ++j) {
                    g.times.push_back(run[j].to);
                    g.beats.push_back(bars[j] * n);
                    if (std::abs(ratio[j] - 1) > 0.035) g.kind = Recount::Kind::tempo;
                }
                groups.push_back(std::move(g));
            } else if (needed) {
                // Sin inicios de compas fiables dentro: solo si el conjunto mide compases enteros.
                const double m = seconds / std::sqrt(left * right);
                const int whole = static_cast<int>(std::lround(m));
                if (whole >= 1 && std::abs(m - whole) < 0.15 && std::abs(counted - whole * n) >= kOff) {
                    g.times.push_back(run[end - 1].to);
                    g.beats.push_back(whole * n);
                    g.kind = Recount::Kind::unclear;
                    groups.push_back(std::move(g));
                } else {
                    out.doubts.push_back({run[k].from, run[end - 1].to});
                }
            }
            k = end;
        }
    }
    if (groups.empty()) return out;

    std::vector<Beat> made;
    std::vector<std::pair<int, int>> ranges;
    std::size_t next = 0; // primer pulso antiguo sin copiar
    const auto keep = [&](std::size_t until) {
        for (; next < until; ++next) made.push_back(beats[next]), out.source.push_back(static_cast<int>(next));
    };
    for (auto& g : groups) {
        // Los extremos se quedan en el pulso que ya habia, si estaba ahi.
        for (double* t : {&g.times.front(), &g.times.back()}) {
            const auto i = static_cast<std::size_t>(std::clamp<long long>(std::llround(counter.beatAt(*t)), 0, static_cast<long long>(raw.size()) - 1));
            const double period = i + 1 < raw.size() ? raw[i + 1] - raw[i] : raw[i] - raw[i - 1];
            if (std::abs(raw[i] - *t) < 0.25 * period) *t = raw[i];
        }
        int total = 0;
        for (int b : g.beats) total += b;
        const double period = (g.times.back() - g.times.front()) / total;
        const auto first = static_cast<std::size_t>(std::lower_bound(raw.begin(), raw.end(), g.times.front() - 0.4 * period) - raw.begin());
        const auto last = static_cast<std::size_t>(std::upper_bound(raw.begin(), raw.end(), g.times.back() + 0.4 * period) - raw.begin());
        if (first < next || last <= first) continue;
        bool user = false;
        for (std::size_t i = first; i < last && i < locked.size(); ++i) user = user || locked[i];
        if (user) continue;
        keep(first);
        const int start = static_cast<int>(made.size());
        for (std::size_t s = 0; s < g.beats.size(); ++s) {
            const double step = (g.times[s + 1] - g.times[s]) / g.beats[s];
            for (int j = 0; j <= g.beats[s]; ++j) {
                if (j == g.beats[s] && s + 1 < g.beats.size()) break;
                const double t = j == g.beats[s] ? g.times[s + 1] : g.times[s] + j * step;
                int same = -1;
                for (std::size_t i = first; i < last; ++i)
                    if (std::abs(raw[i] - t) < 0.25 * step && (same < 0 || std::abs(raw[i] - t) < std::abs(raw[static_cast<std::size_t>(same)] - t)))
                        same = static_cast<int>(i);
                Beat b;
                if (same >= 0) b = beats[static_cast<std::size_t>(same)];
                else b.evidence = 0.7;
                b.time = t;
                b.weight = 0.8;
                b.downbeat = j % n == 0 ? 0.9 : 0.02;
                made.push_back(b);
                out.source.push_back(same);
            }
        }
        next = last;
        ranges.push_back({start, static_cast<int>(made.size()) - 1});
        out.recounts.push_back({g.kind, g.times.front(), g.times.back(), static_cast<int>(last - first) - 1, total});
    }
    if (out.recounts.empty()) {
        out.source.clear();
        return out;
    }
    keep(beats.size());
    a.tracking.beats = std::move(made);
    a.map = TempoMap::fit(a.tracking.beats, 0.5);
    followBeats(a, ranges);
    bool found = false;
    for (std::size_t i = 0; i < a.tracking.beats.size(); ++i) {
        if (a.tracking.beats[i].weight <= 0) continue;
        if (!found) a.firstBeat = static_cast<double>(i);
        found = true;
        a.lastBeat = static_cast<double>(i);
    }
    return out;
}

namespace {
constexpr double kChange = 0.04; // por debajo es deriva corriente

double seconds(const BarTempo& b) { return b.beats * 60.0 / b.bpm; }

double average(const std::vector<BarTempo>& bars, int first, int last) {
    double beats = 0, time = 0;
    for (int i = first; i < last; ++i) beats += bars[static_cast<std::size_t>(i)].beats, time += seconds(bars[static_cast<std::size_t>(i)]);
    return time > 0 ? 60.0 * beats / time : 0;
}
} // namespace

std::vector<TempoRun> findTempoRuns(const std::vector<BarTempo>& bars) {
    const int size = static_cast<int>(bars.size());
    std::vector<TempoRun> out;
    if (size < 6) return out;
    const auto bpm = [&](int i) { return bars[static_cast<std::size_t>(i)].bpm; };
    const auto solid = [&](int i) { return bars[static_cast<std::size_t>(i)].reliable; };
    // ¿Los 4 compases desde `from` son estables entre si? Devuelve su mediana, o 0.
    const auto steady = [&](int from) {
        if (from + 4 > size) return 0.0;
        std::vector<double> v;
        for (int i = from; i < from + 4; ++i) v.push_back(bpm(i));
        const double m = dsp::median(v);
        for (double x : v)
            if (std::abs(x / m - 1) > 0.025) return 0.0;
        return m;
    };
    int start = 0;
    while (start < size && !(steady(start) > 0)) ++start;
    if (start >= size) return out;

    std::vector<int> plateau(static_cast<std::size_t>(size), 0); // -1: fuera de todo tramo estable
    std::vector<std::vector<double>> levels(1);
    std::vector<double> recent;
    const auto level = [&] {
        return dsp::median(std::vector<double>(recent.end() - static_cast<std::ptrdiff_t>(std::min<std::size_t>(8, recent.size())), recent.end()));
    };
    for (int i = start; i < start + 4; ++i) recent.push_back(bpm(i)), levels[0].push_back(bpm(i));
    for (int i = start + 4; i < size;) {
        const double ref = level();
        const auto near = [&](int k) { return !solid(k) || std::abs(bpm(k) / ref - 1) <= kChange; };
        if (near(i)) {
            plateau[static_cast<std::size_t>(i)] = static_cast<int>(levels.size()) - 1;
            if (solid(i)) recent.push_back(bpm(i)), levels.back().push_back(bpm(i));
            ++i;
            continue;
        }
        int k = i + 1;
        double fresh = 0;
        double peak = std::abs(bpm(i) / ref - 1);
        for (; k < size; ++k) {
            if (near(k) && (k + 1 >= size || near(k + 1))) break;
            if (const double m = steady(k); m > 0 && std::abs(m / ref - 1) > kChange) {
                fresh = m;
                break;
            }
            peak = std::max(peak, std::abs(bpm(k) / ref - 1));
        }
        if (k - i >= 2 || peak > 0.07 || fresh > 0) {
            for (int j = i; j < k; ++j) plateau[static_cast<std::size_t>(j)] = -1;
        } else { // un compas suelto apenas distinto: ruido
            for (int j = i; j < k; ++j) plateau[static_cast<std::size_t>(j)] = static_cast<int>(levels.size()) - 1;
        }
        if (fresh > 0) {
            levels.emplace_back();
            recent.clear();
            for (int j = k; j < k + 4; ++j) {
                recent.push_back(bpm(j));
                levels.back().push_back(bpm(j));
                plateau[static_cast<std::size_t>(j)] = static_cast<int>(levels.size()) - 1;
            }
            k += 4;
        }
        i = k;
    }
    // Antes del primer tramo estable: la misma regla, mirando hacia atras.
    for (int i = start - 1, odd = 0; i >= 0; --i) {
        const double ref = dsp::median(std::vector<double>(levels[0].begin(), levels[0].begin() + std::min<std::ptrdiff_t>(8, static_cast<std::ptrdiff_t>(levels[0].size()))));
        const bool off = solid(i) && std::abs(bpm(i) / ref - 1) > kChange;
        odd = off ? odd + 1 : 0;
        if (odd >= 2) plateau[static_cast<std::size_t>(i)] = plateau[static_cast<std::size_t>(i + 1)] = -1;
    }

    std::size_t main = 0;
    for (std::size_t p = 1; p < levels.size(); ++p)
        if (levels[p].size() > levels[main].size()) main = p;
    const double usual = dsp::median(levels[main]);
    std::vector<bool> special(static_cast<std::size_t>(size), false);
    for (int i = 0; i < size; ++i) {
        const int p = plateau[static_cast<std::size_t>(i)];
        special[static_cast<std::size_t>(i)] = p < 0 || std::abs(dsp::median(levels[static_cast<std::size_t>(p)]) / usual - 1) > kChange;
    }
    for (int i = 0; i < size;) {
        if (!special[static_cast<std::size_t>(i)]) {
            ++i;
            continue;
        }
        int end = i;
        while (end < size && special[static_cast<std::size_t>(end)]) ++end;
        // Los bordes que apenas se apartan quedan fuera.
        std::vector<double> around;
        for (int k = i - 1; k >= 0 && around.size() < 8; --k)
            if (!special[static_cast<std::size_t>(k)] && solid(k)) around.push_back(bpm(k));
        for (int k = end, taken = 0; k < size && taken < 8; ++k)
            if (!special[static_cast<std::size_t>(k)] && solid(k)) around.push_back(bpm(k)), ++taken;
        const double base = around.empty() ? usual : dsp::median(around);
        double peak = 0;
        for (int k = i; k < end; ++k) peak = std::max(peak, std::abs(bpm(k) / base - 1));
        int from = i, to = end;
        const double least = std::clamp(0.35 * peak, 0.03, 0.06);
        while (from < to && std::abs(bpm(from) / base - 1) < least) ++from;
        while (to > from && std::abs(bpm(to - 1) / base - 1) < least) --to;
        i = end;
        if (from >= to || peak <= kChange) continue;
        TempoRun r = measureRun(bars, from, to);
        r.base = base;
        // El ultimo compas suelto suele ser el remate de la cancion, no un cambio de tempo.
        if (r.toEnd && r.last - r.first < 2) continue;
        if (std::abs(r.natural / base - 1) > 0.03) out.push_back(r);
    }
    return out;
}

TempoRun measureRun(const std::vector<BarTempo>& bars, int first, int last) {
    TempoRun r;
    const int size = static_cast<int>(bars.size());
    r.first = std::clamp(first, 0, size);
    r.last = std::clamp(last, r.first, size);
    r.toEnd = r.last >= size;
    r.natural = average(bars, r.first, r.last);
    // Si el tramo se asienta en un tempo, ese es el suyo (sin contar la transicion).
    if (r.last - r.first >= 8) {
        std::vector<double> v;
        for (int i = r.first; i < r.last; ++i) v.push_back(bars[static_cast<std::size_t>(i)].bpm);
        const double m = dsp::median(v);
        const auto close = std::count_if(v.begin(), v.end(), [&](double x) { return std::abs(x / m - 1) < 0.03; });
        if (close * 2 > static_cast<std::ptrdiff_t>(v.size())) r.natural = m;
    }
    std::vector<double> around;
    for (int k = r.first - 1; k >= 0 && around.size() < 8; --k) around.push_back(bars[static_cast<std::size_t>(k)].bpm);
    for (int k = r.last, taken = 0; k < size && taken < 8; ++k, ++taken) around.push_back(bars[static_cast<std::size_t>(k)].bpm);
    r.base = around.empty() ? r.natural : dsp::median(around);
    return r;
}

} // namespace pipo
