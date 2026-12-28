#include "BarEdit.h"

#include <algorithm>
#include <cmath>

namespace pipoapp {
namespace {

constexpr double kMinGap = 0.06; // separacion minima entre dos pulsos

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2;
}

// Alarga el mapa por el final (los indices de antes no cambian).
void reach(BarState& s, int beat) {
    const double step = s.period(static_cast<int>(s.times.size()) - 1);
    while (static_cast<int>(s.times.size()) <= beat) {
        s.times.push_back(s.times.back() + step);
        s.source.push_back(-1);
        s.placed.push_back(0);
    }
}

// Reparte por igual los pulsos que hay entre `from` y `to`.
void spread(BarState& s, int from, int to) {
    for (int i = from + 1; i < to; ++i)
        s.times[static_cast<std::size_t>(i)] = s.times[static_cast<std::size_t>(from)] +
                                               (s.times[static_cast<std::size_t>(to)] - s.times[static_cast<std::size_t>(from)]) *
                                                   (i - from) / (to - from);
}

// Sustituye los pulsos entre `from` y `to` (que se quedan) por `count` intervalos iguales.
void recount(BarState& s, int from, int to, int count) {
    const auto a = static_cast<std::ptrdiff_t>(from), b = static_cast<std::ptrdiff_t>(to);
    std::vector<double> times;
    std::vector<int> source;
    const double start = s.times[static_cast<std::size_t>(from)], end = s.times[static_cast<std::size_t>(to)];
    for (int i = 1; i < count; ++i) {
        const double t = start + (end - start) * i / count;
        int same = -1; // si ya habia un pulso ahi, se conserva su historia
        for (int j = from + 1; j < to; ++j)
            if (std::abs(s.times[static_cast<std::size_t>(j)] - t) < 0.25 * (end - start) / count)
                same = s.source[static_cast<std::size_t>(j)];
        times.push_back(t);
        source.push_back(same);
    }
    s.times.erase(s.times.begin() + a + 1, s.times.begin() + b);
    s.times.insert(s.times.begin() + a + 1, times.begin(), times.end());
    s.source.erase(s.source.begin() + a + 1, s.source.begin() + b);
    s.source.insert(s.source.begin() + a + 1, source.begin(), source.end());
    s.placed.erase(s.placed.begin() + a + 1, s.placed.begin() + b);
    s.placed.insert(s.placed.begin() + a + 1, times.size(), 0);
}

bool move(BarState& s, const BarEdit& e) {
    const int j = s.lineNear(e.at);
    if (j < 0) return false;
    const int k = s.lines[static_cast<std::size_t>(j)];
    if (k < 0) return false;
    const auto [low, high] = moveLimits(s, j);
    if (e.to < low - 1e-9 || e.to > high + 1e-9) return false;
    const int a = j > 0 ? std::max(0, s.lines[static_cast<std::size_t>(j - 1)]) : k;
    const int b = j + 1 < static_cast<int>(s.lines.size()) ? s.lines[static_cast<std::size_t>(j + 1)] : k;
    reach(s, b);
    s.times[static_cast<std::size_t>(k)] = e.to;
    s.placed[static_cast<std::size_t>(k)] = 1;
    spread(s, a, k);
    spread(s, k, b);
    return true;
}

bool shift(BarState& s, const BarEdit& e) {
    const int j = s.lineNear(e.at);
    if (j < 0 || e.amount == 0) return false;
    auto lines = s.lines;
    const int origin = lines.front();
    const int end = e.onward ? static_cast<int>(lines.size()) : j + 1;
    for (int m = j; m < end; ++m) lines[static_cast<std::size_t>(m)] += e.amount;
    // El principio de la salida no se mueve: el primer "1" deja delante un compas corto.
    if (j == 0) lines.insert(lines.begin(), origin);
    std::vector<int> kept{lines.front()};
    for (std::size_t m = 1; m < lines.size(); ++m)
        if (lines[m] > kept.back()) kept.push_back(lines[m]);
    if (!e.onward && j > 0 && kept.size() != lines.size()) return false; // se comeria un compas entero
    if (kept == s.lines) return false;
    s.lines = std::move(kept);
    return true;
}

bool count(BarState& s, const BarEdit& e) {
    const int j = s.lineNear(e.at);
    if (j < 0 || j + 1 >= static_cast<int>(s.lines.size()) || e.amount == 0) return false;
    const int from = s.lines[static_cast<std::size_t>(j)], to = s.lines[static_cast<std::size_t>(j + 1)];
    if (from < 0 || to - from + e.amount < 1) return false;
    reach(s, to + 1);
    // Las lineas siguen en el mismo numero de pulso: lo que viene detras se corre un tiempo.
    recount(s, from, to, to - from + e.amount);
    return true;
}

bool passage(BarState& s, const BarEdit& e, int size) {
    if (e.lines.size() < 2 || size < 1) return false;
    std::vector<double> gaps;
    for (std::size_t i = 1; i < e.lines.size(); ++i) {
        if (!(e.lines[i] > e.lines[i - 1])) return false;
        gaps.push_back(e.lines[i] - e.lines[i - 1]);
    }
    const double bar = median(gaps), pulse = bar / size;
    const double first = e.lines.front(), last = e.lines.back();
    // Lineas que se quedan: la ultima claramente antes y la primera claramente despues.
    int before = 0;
    for (int j = 0; j < static_cast<int>(s.lines.size()); ++j)
        if (s.timeAt(s.lines[static_cast<std::size_t>(j)]) < first - 0.5 * bar) before = j;
    int after = before + 1;
    while (after < static_cast<int>(s.lines.size()) && s.timeAt(s.lines[static_cast<std::size_t>(after)]) <= last + 0.5 * bar) ++after;
    if (after >= static_cast<int>(s.lines.size())) return false;
    const int a = std::max(0, s.lines[static_cast<std::size_t>(before)]), b = s.lines[static_cast<std::size_t>(after)];
    reach(s, b);
    const double start = s.times[static_cast<std::size_t>(a)], end = s.times[static_cast<std::size_t>(b)];
    if (!(end > last + kMinGap)) return false;
    // Si el primer "1" marcado es el principio mismo, se coloca en el pulso que abre la salida.
    const bool atStart = !(start < first - 0.5 * pulse);
    std::vector<double> times;
    std::vector<char> placed;
    std::vector<int> lines; // indices nuevos
    const auto lead = atStart ? 0 : std::max(1, static_cast<int>(std::lround((first - start) / pulse)));
    for (int i = 1; i < lead; ++i) times.push_back(start + (first - start) * i / lead), placed.push_back(0);
    int at = a + lead;
    if (!atStart) times.push_back(first), placed.push_back(1);
    lines.push_back(at);
    for (std::size_t i = 1; i < e.lines.size(); ++i) {
        const double from = e.lines[i - 1], to = e.lines[i];
        const int bars = std::max(1, static_cast<int>(std::lround((to - from) / bar)));
        for (int k = 1; k <= bars * size; ++k) {
            times.push_back(from + (to - from) * k / (bars * size));
            placed.push_back(k % size == 0 ? 1 : 0);
            ++at;
            if (k % size == 0) lines.push_back(at);
        }
    }
    const int tail = std::max(1, static_cast<int>(std::lround((end - last) / pulse)));
    for (int i = 1; i < tail; ++i) times.push_back(last + (end - last) * i / tail), placed.push_back(0);
    const int next = at + tail; // indice nuevo de `b`
    const int delta = next - b;

    const auto x = static_cast<std::ptrdiff_t>(a), y = static_cast<std::ptrdiff_t>(b);
    s.times.erase(s.times.begin() + x + 1, s.times.begin() + y);
    s.times.insert(s.times.begin() + x + 1, times.begin(), times.end());
    s.source.erase(s.source.begin() + x + 1, s.source.begin() + y);
    s.source.insert(s.source.begin() + x + 1, times.size(), -1);
    s.placed.erase(s.placed.begin() + x + 1, s.placed.begin() + y);
    s.placed.insert(s.placed.begin() + x + 1, placed.begin(), placed.end());
    if (atStart) s.times[static_cast<std::size_t>(a)] = first, s.placed[static_cast<std::size_t>(a)] = 1;

    std::vector<int> all(s.lines.begin(), s.lines.begin() + before + 1);
    for (int l : lines)
        if (l > all.back()) all.push_back(l);
    for (int j = after; j < static_cast<int>(s.lines.size()); ++j) all.push_back(s.lines[static_cast<std::size_t>(j)] + delta);
    s.lines = std::move(all);
    return true;
}

double weight(const std::vector<double>& onsets, const std::vector<float>& strength, std::size_t i) {
    return i < strength.size() && i < onsets.size() ? static_cast<double>(strength[i]) : 1.0;
}

// El mayor golpe en torno a un instante: "fuerte" es relativo a lo que suena cerca.
double loudestNear(const std::vector<double>& onsets, const std::vector<float>& strength, double time) {
    double top = 0;
    for (auto i = static_cast<std::size_t>(std::lower_bound(onsets.begin(), onsets.end(), time - 1.5) - onsets.begin());
         i < onsets.size() && onsets[i] <= time + 1.5; ++i)
        top = std::max(top, weight(onsets, strength, i));
    return top;
}

} // namespace

double BarState::period(int beat) const {
    const int n = static_cast<int>(times.size());
    if (n < 2) return 0.5;
    const int i = std::clamp(beat, 0, n - 1);
    const int a = std::max(0, i - 4), b = std::min(n - 1, a + 8);
    return (times[static_cast<std::size_t>(b)] - times[static_cast<std::size_t>(a)]) / std::max(1, b - a);
}

double BarState::timeAt(int beat) const {
    const int n = static_cast<int>(times.size());
    if (beat < 0) return times.front() + beat * period(0);
    if (beat >= n) return times.back() + (beat - n + 1) * period(n - 1);
    return times[static_cast<std::size_t>(beat)];
}

int BarState::lineNear(double time) const {
    int best = -1;
    double distance = 1e9;
    for (std::size_t j = 0; j < lines.size(); ++j)
        if (const double d = std::abs(timeAt(lines[j]) - time); d < distance) distance = d, best = static_cast<int>(j);
    return best >= 0 && distance <= 0.6 * period(lines[static_cast<std::size_t>(best)]) ? best : -1;
}

BarState makeBarState(std::vector<double> times, std::vector<int> lines) {
    BarState s;
    s.times = std::move(times);
    s.lines = std::move(lines);
    for (std::size_t i = 0; i < s.times.size(); ++i) s.source.push_back(static_cast<int>(i));
    s.placed.assign(s.times.size(), 0);
    return s;
}

std::pair<double, double> moveLimits(const BarState& s, int j) {
    const int k = s.lines[static_cast<std::size_t>(j)];
    const int a = j > 0 ? std::max(0, s.lines[static_cast<std::size_t>(j - 1)]) : k;
    const int b = j + 1 < static_cast<int>(s.lines.size()) ? s.lines[static_cast<std::size_t>(j + 1)] : k;
    const double low = a < k ? s.timeAt(a) + kMinGap * (k - a) : 0.0;
    const double high = b > k ? s.timeAt(b) - kMinGap * (b - k) : s.timeAt(k) + 2 * s.period(k);
    return {low, high};
}

bool applyBarEdit(BarState& state, const BarEdit& edit, int beatsPerBar) {
    if (state.times.size() < 2 || state.lines.size() < 2) return false;
    auto next = state;
    const auto attempt = [&](const BarEdit& e) {
        next = state;
        switch (e.type) {
            case BarEdit::Type::move: return move(next, e);
            case BarEdit::Type::shift: return shift(next, e);
            case BarEdit::Type::count: return count(next, e);
            case BarEdit::Type::passage: return passage(next, e, beatsPerBar);
        }
        return false;
    };
    bool done = attempt(edit);
    // Si cambiaron los pulsos de debajo, el "1" al que se referia puede no estar ya exactamente ahi:
    // se usa el mas cercano (para un "1" movido, el mas cercano a donde se puso).
    if (!done && edit.type != BarEdit::Type::passage) {
        const double wanted = edit.type == BarEdit::Type::move ? edit.to : edit.at;
        int best = -1;
        for (int j = 0; j < static_cast<int>(state.lines.size()); ++j)
            if (best < 0 || std::abs(state.timeAt(state.lines[static_cast<std::size_t>(j)]) - wanted) <
                                std::abs(state.timeAt(state.lines[static_cast<std::size_t>(best)]) - wanted))
                best = j;
        const int k = best < 0 ? -1 : state.lines[static_cast<std::size_t>(best)];
        if (k >= 0 && std::abs(state.timeAt(k) - wanted) < 0.6 * state.period(k) * std::max(1, beatsPerBar)) {
            auto adapted = edit;
            adapted.at = state.timeAt(k);
            done = attempt(adapted);
        }
    }
    if (!done) return false;
    for (std::size_t i = 1; i < next.times.size(); ++i)
        if (!(next.times[i] > next.times[i - 1])) return false;
    state = std::move(next);
    return true;
}

double magnetTime(const std::vector<double>& onsets, const std::vector<float>& strength, double time, double window) {
    double best = time, score = -1, nearest = time, distance = window;
    for (auto i = static_cast<std::size_t>(std::lower_bound(onsets.begin(), onsets.end(), time - window) - onsets.begin());
         i < onsets.size() && onsets[i] <= time + window; ++i) {
        const double d = std::abs(onsets[i] - time), w = weight(onsets, strength, i);
        if (d < distance) distance = d, nearest = onsets[i];
        if (w < 0.5 * loudestNear(onsets, strength, onsets[i])) continue;
        if (const double value = w * (1 - 0.6 * d / window); value > score) score = value, best = onsets[i];
    }
    return score >= 0 ? best : nearest;
}

std::vector<double> strongHits(const std::vector<double>& onsets, const std::vector<float>& strength, double from, double to) {
    std::vector<double> out;
    for (auto i = static_cast<std::size_t>(std::lower_bound(onsets.begin(), onsets.end(), from) - onsets.begin());
         i < onsets.size() && onsets[i] <= to; ++i)
        if (weight(onsets, strength, i) >= 0.5 * loudestNear(onsets, strength, onsets[i])) out.push_back(onsets[i]);
    return out;
}

TapFit fitTaps(std::vector<double> taps, const std::vector<double>& onsets, const std::vector<float>& strength, double barHint) {
    TapFit fit;
    std::sort(taps.begin(), taps.end());
    const int total = static_cast<int>(taps.size());
    if (total < kMinTaps) return fit;

    // 1. Retraso constante de la persona (reaccion y salida de audio): el que mas marcas pone sobre golpes
    // fuertes. Se prefieren retrasos pequeños para no saltar al golpe de al lado.
    double top = -1;
    for (int step = -24; step <= 80; ++step) {
        const double offset = 0.005 * step;
        double sum = 0;
        for (double tap : taps) {
            const double time = tap - offset;
            double best = 0;
            for (auto i = static_cast<std::size_t>(std::lower_bound(onsets.begin(), onsets.end(), time - 0.07) - onsets.begin());
                 i < onsets.size() && onsets[i] <= time + 0.07; ++i) {
                const double loud = loudestNear(onsets, strength, onsets[i]);
                const double w = loud > 0 ? weight(onsets, strength, i) / loud : 0;
                const double d = (onsets[i] - time) / 0.03;
                best = std::max(best, w * w * std::exp(-d * d));
            }
            sum += best;
        }
        const double prior = (offset - 0.08) / 0.25;
        sum *= std::exp(-prior * prior);
        if (sum > top + 1e-9) top = sum, fit.offset = offset;
    }

    // 2. Cada marca, al golpe fuerte que tiene al lado.
    std::vector<double> moved;
    for (double tap : taps) moved.push_back(magnetTime(onsets, strength, tap - fit.offset, 0.09));

    // 3. La serie coherente mas larga: distancias de uno o varios compases. Lo demas se descarta.
    std::vector<double> gaps;
    for (std::size_t i = 1; i < moved.size(); ++i) gaps.push_back(moved[i] - moved[i - 1]);
    double bar = median(gaps);
    if (barHint > 0 && std::abs(bar / barHint - 1) > 0.3) {
        // Con pocas marcas y alguna mala, la mediana no sirve: se mira cuantas distancias casan con el compas conocido.
        int close = 0;
        for (double g : gaps) close += std::abs(g / barHint - 1) < 0.2;
        if (close * 2 >= static_cast<int>(gaps.size())) bar = barHint;
    }
    if (!(bar > 0.3)) return fit;
    const auto bars = [bar](double gap) {
        const int k = static_cast<int>(std::lround(gap / bar));
        return k >= 1 && k <= 4 && std::abs(gap - k * bar) < 0.18 * bar ? k : 0;
    };
    std::vector<double> best;
    for (std::size_t start = 0; start < moved.size(); ++start) {
        std::vector<double> run{moved[start]};
        for (std::size_t i = start + 1; i < moved.size(); ++i)
            if (bars(moved[i] - run.back()) > 0) run.push_back(moved[i]);
        if (run.size() > best.size()) best = run;
    }
    if (static_cast<int>(best.size()) < kMinTaps) return fit;
    fit.rejected = total - static_cast<int>(best.size());
    fit.bars.push_back(best.front());
    for (std::size_t i = 1; i < best.size(); ++i) {
        const int k = bars(best[i] - best[i - 1]);
        const double from = fit.bars.back();
        for (int m = 1; m < k; ++m)
            fit.bars.push_back(magnetTime(onsets, strength, from + (best[i] - from) * m / k, 0.09)), ++fit.filled;
        fit.bars.push_back(best[i]);
    }
    return fit;
}

} // namespace pipoapp
