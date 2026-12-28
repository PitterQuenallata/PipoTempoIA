#include "pipo/BarFix.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include "Dsp.h"
#include "pipo/Bars.h"

namespace pipo {

BarReport findBarIssues(const Analysis& a, int size) {
    BarReport report;
    const auto& beats = a.tracking.beats;
    if (size < 2 || beats.size() < static_cast<std::size_t>(3 * size) || beats.front().downbeat < 0) return report;
    std::vector<double> q;
    for (const auto& b : beats) q.push_back(std::max(0.0, b.downbeat));
    const auto position = estimateBars(q, size).position;
    for (std::size_t i = 0; i < position.size(); ++i)
        if (position[i] == 0) report.starts.push_back(static_cast<int>(i));
    const auto& starts = report.starts;
    const auto time = [&](int i) { return beats[static_cast<std::size_t>(i)].time; };
    const auto down = [&](int i) { return beats[static_cast<std::size_t>(i)].downbeat; };
    const int n = static_cast<int>(beats.size());

    for (std::size_t j = 0; j + 1 < starts.size(); ++j) {
        const int from = starts[j], to = starts[j + 1], counted = to - from;
        // Periodo local: mediana de los intervalos que rodean el compas.
        std::vector<double> around;
        for (int i = std::max(1, from - 24); i < std::min(n, to + 24); ++i) around.push_back(time(i) - time(i - 1));
        const double period = dsp::median(around);
        if (!(period > 0)) continue;
        const double measured = (time(to) - time(from)) / period;
        const int whole = static_cast<int>(std::lround(measured));
        const double error = std::abs(measured - whole);
        if (counted == size && whole == size) continue;
        if (time(from) < a.firstAudible - 0.1) continue;

        // Los pulsos que tocan, entre dos primeros tiempos claros y repartidos por igual: es un compas
        // normal a otro tempo, no uno corto ni largo.
        if (counted == size && down(from) > 0.5 && down(to) > 0.5) {
            const double own = (time(to) - time(from)) / counted;
            bool even = true;
            for (int i = from + 1; i <= to; ++i) even = even && std::abs((time(i) - time(i - 1)) / own - 1) < 0.12;
            if (even) continue;
        }

        BarIssue issue;
        issue.start = from;
        issue.counted = counted;
        issue.beats = whole;
        issue.time = time(from);
        // Los compases vecinos: cuantos estan completos y con primer tiempo claro.
        int good = 0, seen = 0;
        for (auto k = static_cast<std::ptrdiff_t>(j) - 2; k <= static_cast<std::ptrdiff_t>(j) + 2; ++k) {
            if (k == static_cast<std::ptrdiff_t>(j) || k < 0 || k + 1 >= static_cast<std::ptrdiff_t>(starts.size())) continue;
            const auto u = static_cast<std::size_t>(k);
            ++seen;
            good += starts[u + 1] - starts[u] == size && down(starts[u]) > 0.5;
        }
        const double neighbours = seen ? static_cast<double>(good) / seen : 0.0;
        const double edges = std::min(down(from), down(to));
        if (whole == size && error < 0.35) {
            // El compas dura lo que debe: el detector salto o duplico un pulso.
            issue.kind = BarIssue::Kind::slip;
            issue.confidence = std::clamp((1 - error) * (0.4 + 0.6 * neighbours), 0.0, 1.0);
        } else if (whole >= 1 && whole < 2 * size && whole != size && error < 0.25) {
            issue.kind = whole < size ? BarIssue::Kind::shortBar : BarIssue::Kind::longBar;
            issue.confidence = std::clamp(std::min(1.0, edges * 1.25) * neighbours * (1 - error), 0.0, 1.0);
            if (seen < 3) issue.confidence = std::min(issue.confidence, 0.5);
        } else {
            issue.kind = BarIssue::Kind::unclear;
        }
        report.issues.push_back(issue);
    }
    return report;
}

Analysis renumberBars(const Analysis& a, const std::vector<BarIssue>& slips, std::vector<int>& source) {
    const auto& beats = a.tracking.beats;
    auto out = a;
    source.clear();
    std::vector<Beat> made;
    std::size_t next = 0;
    for (std::size_t i = 0; i < beats.size();) {
        while (next < slips.size() && static_cast<std::size_t>(slips[next].start) < i) ++next;
        made.push_back(beats[i]);
        source.push_back(static_cast<int>(i));
        const bool slip = next < slips.size() && static_cast<std::size_t>(slips[next].start) == i && slips[next].beats > 0 &&
                          slips[next].beats != slips[next].counted &&
                          i + static_cast<std::size_t>(slips[next].counted) < beats.size();
        if (!slip) {
            ++i;
            continue;
        }
        const auto end = i + static_cast<std::size_t>(slips[next].counted);
        const int count = slips[next].beats;
        const double from = beats[i].time, step = (beats[end].time - from) / count;
        for (int k = 1; k < count; ++k) {
            Beat b;
            b.time = from + k * step;
            b.weight = 0.5;
            b.evidence = 0.7;
            b.downbeat = 0.02;
            int same = -1; // si ya habia un pulso ahi, se conserva
            for (auto j = i + 1; j < end; ++j)
                if (std::abs(beats[j].time - b.time) < 0.2 * step) same = static_cast<int>(j);
            if (same >= 0) {
                b = beats[static_cast<std::size_t>(same)];
                b.downbeat = std::min(b.downbeat, 0.02);
            }
            made.push_back(b);
            source.push_back(same);
        }
        i = end;
        ++next;
    }
    out.tracking.beats = std::move(made);
    out.map = TempoMap::fit(out.tracking.beats, 0.5);
    bool found = false;
    for (std::size_t i = 0; i < out.tracking.beats.size(); ++i) {
        if (out.tracking.beats[i].weight <= 0) continue;
        if (!found) out.firstBeat = static_cast<double>(i);
        found = true;
        out.lastBeat = static_cast<double>(i);
    }
    return out;
}

bool preferCut(int beats, int size) {
    if (beats < size) return beats < size - beats;    // quitar el compas corto entero o completarlo
    return beats - size <= 2 * size - beats;          // quitar lo que sobra o completar otro compas
}

namespace {
// Contorno de energia de un pulso (16 puntos).
using FrameAt = std::function<double(double)>; // pulso -> muestra

std::vector<double> contour(const AudioBuffer& audio, const FrameAt& frame, double beat) {
    std::vector<double> out(16, 0.0);
    const auto n = static_cast<long long>(audio.frames());
    for (int k = 0; k < 16; ++k) {
        const auto a = std::llround(frame(beat + k / 16.0)), b = std::llround(frame(beat + (k + 1) / 16.0));
        double sum = 0;
        for (auto i = std::max(0LL, a); i < std::min(n, b); ++i)
            for (const auto& c : audio.channels) sum += static_cast<double>(c[static_cast<std::size_t>(i)]) * c[static_cast<std::size_t>(i)];
        out[static_cast<std::size_t>(k)] = std::sqrt(sum / std::max(1.0, static_cast<double>(b - a)));
    }
    return out;
}

double distance(const AudioBuffer& audio, const FrameAt& frame, double x, double y, int beats) {
    double d = 0, norm = 1e-9;
    for (int k = 0; k < beats; ++k) {
        const auto a = contour(audio, frame, x + k), b = contour(audio, frame, y + k);
        for (std::size_t i = 0; i < a.size(); ++i) {
            d += std::abs(a[i] - b[i]);
            norm += a[i] + b[i];
        }
    }
    return d / norm;
}
} // namespace

namespace {
// `same(x, n)`: esos n pulsos van al mismo tempo que el compas que se arregla.
Splice plan(const AudioBuffer& audio, const FrameAt& frame, double total, const std::function<bool(double, int)>& same,
            double bar, int beats, int size, bool cut) {
    Splice s;
    if (cut) {
        if (beats < size) return {bar, static_cast<double>(beats), 0, 0};
        const int extra = beats - size;
        double best = 1e18;
        // Se conserva el primer tiempo; se busca donde lo que sigue se parece mas a lo quitado.
        for (int j = 1; j <= beats - extra; ++j) {
            const double d = distance(audio, frame, bar + j, bar + j + extra, 1);
            if (d < best) best = d, s = {bar + j, static_cast<double>(extra), 0, 0};
        }
        return s;
    }
    const int have = beats % size, add = size - have; // posiciones que faltan en el ultimo compas
    s.at = bar + beats;
    s.insert = add;
    const double own = bar + beats - have;
    double best = 1e18;
    // Los mismos pulsos de un compas vecino: el que mas se parezca en los pulsos que si hay.
    for (double other : {bar - size, bar + beats, bar - 2 * size, bar + beats + size}) {
        if (other < 0 || other + size > total || !same(other, size)) continue;
        const double d = distance(audio, frame, own, other, std::max(1, have));
        if (d < best) best = d, s.from = other + have;
    }
    if (best > 1e17) s.from = std::max(0.0, bar + beats - add);
    return s;
}

} // namespace

Splice planSplice(const AudioBuffer& audio, double fpb, double bar, int beats, int size, bool cut) {
    return plan(
        audio, [fpb](double b) { return b * fpb; }, static_cast<double>(audio.frames()) / fpb,
        [](double, int) { return true; }, bar, beats, size, cut);
}

Splice planSplice(const AudioBuffer& audio, const TimeGrid& grid, double bar, int beats, int size, bool cut) {
    const double sr = audio.sampleRate;
    if (grid.singleTempo()) return planSplice(audio, sr * 60.0 / grid.bpm(), bar, beats, size, cut);
    const double bpm = grid.bpmAt(bar);
    return plan(
        audio, [&grid, sr](double b) { return grid.seconds(b) * sr; }, grid.beat(audio.duration()),
        [&grid, bpm](double from, int n) {
            for (int k = 0; k < n; ++k)
                if (grid.bpmAt(from + k + 0.5) != bpm) return false;
            return true;
        },
        bar, beats, size, cut);
}

std::vector<Piece> assemblePieces(double total, std::vector<Splice> splices) {
    std::sort(splices.begin(), splices.end(), [](const Splice& a, const Splice& b) { return a.at < b.at; });
    std::vector<Piece> pieces;
    double at = 0;
    const auto add = [&](double from, double length) {
        if (length > 1e-9) pieces.push_back({from, length});
    };
    for (const auto& s : splices) {
        const double where = std::clamp(s.at, at, total);
        add(at, where - at);
        add(s.from, s.insert);
        at = std::min(total, where + s.remove);
    }
    add(at, total - at);
    return pieces;
}

namespace {
AudioBuffer join(const AudioBuffer& audio, const FrameAt& frame, const FrameAt& placed, const std::vector<Piece>& pieces) {
    struct Part {
        long long from, out, length;
    };
    std::vector<Part> parts;
    long long length = 0;
    double beats = 0;
    for (const auto& p : pieces) {
        // Las uniones se redondean sobre la salida: los errores no se acumulan.
        const auto start = std::llround(placed(beats)), end = std::llround(placed(beats + p.length));
        parts.push_back({std::llround(frame(p.from)), start, end - start});
        beats += p.length;
        length = end;
    }
    AudioBuffer out(audio.numChannels(), static_cast<std::size_t>(length), audio.sampleRate);
    const auto n = static_cast<long long>(audio.frames());
    const auto fade = static_cast<long long>(0.008 * audio.sampleRate);
    for (std::size_t c = 0; c < out.channels.size(); ++c) {
        const auto& in = audio.channels[c];
        auto& o = out.channels[c];
        const auto read = [&](long long i) { return i >= 0 && i < n ? in[static_cast<std::size_t>(i)] : 0.0f; };
        for (const auto& p : parts)
            for (long long i = 0; i < p.length; ++i) o[static_cast<std::size_t>(p.out + i)] = read(p.from + i);
        for (std::size_t k = 1; k < parts.size(); ++k) {
            const auto& a = parts[k - 1];
            const auto& b = parts[k];
            if (a.from + a.length == b.from) continue;
            const auto f = std::min(fade, a.length);
            for (long long i = 0; i < f; ++i) {
                const float w = static_cast<float>(i + 1) / static_cast<float>(f + 1);
                auto& y = o[static_cast<std::size_t>(b.out - f + i)];
                y = y * (1.0f - w) + read(b.from - f + i) * w;
            }
        }
    }
    return out;
}

} // namespace

AudioBuffer renderPieces(const AudioBuffer& audio, double fpb, const std::vector<Piece>& pieces) {
    const FrameAt frame = [fpb](double b) { return b * fpb; };
    return join(audio, frame, frame, pieces);
}

AudioBuffer renderPieces(const AudioBuffer& audio, const TimeGrid& grid, const std::vector<Piece>& pieces) {
    const double sr = audio.sampleRate;
    if (grid.singleTempo()) return renderPieces(audio, sr * 60.0 / grid.bpm(), pieces);
    const auto after = piecesGrid(grid, pieces);
    return join(
        audio, [&](double b) { return grid.seconds(b) * sr; }, [&](double b) { return after.seconds(b) * sr; }, pieces);
}

TimeGrid piecesGrid(const TimeGrid& grid, const std::vector<Piece>& pieces) {
    TimeGrid out;
    for (const auto& p : pieces)
        for (const auto& segment : grid.slice(p.from, p.length)) out.append(segment);
    return out.empty() ? grid : out;
}

} // namespace pipo
