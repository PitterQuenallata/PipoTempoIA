#include "pipo/Conformer.h"

#include <algorithm>
#include <cmath>

#include "pipo/Bars.h"
#include "pipo/Sections.h"
#include "pipo/SignalsmithStretcher.h"

namespace pipo {
namespace {

constexpr double kMinSeconds = 3.0;
constexpr float kSilencePeak = 1e-3f; // -60 dBFS

void validate(const AudioBuffer& audio) {
    if (audio.numChannels() < 1 || audio.sampleRate < 8000 || audio.sampleRate > 384000)
        throw Error("Formato de audio no admitido");
    for (const auto& c : audio.channels) {
        if (c.size() != audio.frames()) throw Error("Canales de distinta longitud");
        for (float v : c)
            if (!std::isfinite(v)) throw Error("El audio contiene valores no finitos");
    }
    if (audio.duration() < kMinSeconds) throw Error("Audio demasiado corto (minimo 3 s)");
    float peak = 0;
    for (const auto& c : audio.channels)
        for (float v : c) peak = std::max(peak, std::abs(v));
    if (peak < kSilencePeak) throw Error("El audio esta en silencio");
}

void validateBpm(double bpm, const char* what) {
    if (!(bpm >= 40.0 && bpm <= 240.0)) throw Error(std::string(what) + " debe estar entre 40 y 240 BPM");
}

double firstAudibleTime(const AudioBuffer& audio) {
    float peak = 0;
    for (const auto& c : audio.channels)
        for (float v : c) peak = std::max(peak, std::abs(v));
    const float threshold = std::max(kSilencePeak, peak * 0.003f);
    std::size_t first = audio.frames();
    for (const auto& c : audio.channels)
        for (std::size_t i = 0; i < first; ++i)
            if (std::abs(c[i]) > threshold) {
                first = i;
                break;
            }
    return static_cast<double>(first) / audio.sampleRate;
}

std::vector<double> downbeatsOf(const BeatTrackResult& tracking) {
    std::vector<double> q;
    for (const auto& b : tracking.beats) {
        if (b.downbeat < 0) return {};
        q.push_back(b.downbeat);
    }
    return q;
}

// Confianza por tramos y lista de tramos dudosos.
void assessConfidence(Analysis& a, double duration, const std::vector<int>& barPosition) {
    const auto& beats = a.tracking.beats;
    const auto& times = a.map.beatTimes();
    const std::size_t n = beats.size();
    const auto confidenceOf = [&](const Beat& b) { return b.evidence * (b.agree == 0 ? 0.4 : 1.0); };

    for (double from = 0; from < duration; from += 10) {
        const double to = std::min(duration, from + 10);
        double sum = 0;
        int count = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (times[i] >= from && times[i] < to) {
                sum += confidenceOf(beats[i]);
                ++count;
            }
        a.sections.push_back({from, to, count ? sum / count : 0.0, ""});
    }

    const char* reasons[] = {"poca evidencia de pulso", "los motores de IA y clasico no coinciden",
                             "tempo irregular (posibles beats de mas o de menos)", "compas irregular"};
    std::vector<std::vector<bool>> flags(4, std::vector<bool>(n, false));
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i >= 4 ? i - 4 : 0, hi = std::min(n, i + 5);
        double evidence = 0;
        int disagree = 0;
        for (std::size_t k = lo; k < hi; ++k) {
            evidence += beats[k].evidence;
            disagree += beats[k].agree == 0;
        }
        flags[0][i] = evidence / static_cast<double>(hi - lo) < 0.4;
        flags[1][i] = disagree > 0.4 * static_cast<double>(hi - lo);
        // Intervalo de 4 beats frente al de los 48 que los rodean.
        const std::size_t a0 = i >= 24 ? i - 24 : 0, a1 = std::min(n - 1, i + 24);
        if (i >= 2 && i + 2 < n) {
            std::vector<double> local;
            for (std::size_t k = a0; k + 4 <= a1; ++k) local.push_back(times[k + 4] - times[k]);
            if (!local.empty()) {
                std::sort(local.begin(), local.end());
                flags[2][i] = std::abs((times[i + 2] - times[i - 2]) / local[local.size() / 2] - 1) > 0.04;
            }
        }
        // Compas que no encaja en la rejilla fija (solo si hay primeros tiempos).
        if (a.barPhase >= 0 && i < barPosition.size()) {
            const int size = a.beatsPerBar;
            const int expected = (static_cast<int>(i % static_cast<std::size_t>(size)) - a.barPhase + size) % size;
            flags[3][i] = barPosition[i] != expected;
        }
    }

    for (std::size_t r = 0; r < flags.size(); ++r) {
        for (std::size_t i = 0; i < n; ++i) {
            if (!flags[r][i]) continue;
            std::size_t end = i;
            for (std::size_t k = i + 1; k < n && k <= end + 8; ++k) // unir huecos cortos
                if (flags[r][k]) end = k;
            if (end - i + 1 >= 4) {
                double sum = 0;
                for (std::size_t k = i; k <= end; ++k) sum += confidenceOf(beats[k]);
                const double confidence = r == 3 ? a.barConfidence : sum / static_cast<double>(end - i + 1);
                a.doubtful.push_back({std::max(0.0, times[i]), std::min(duration, times[end]), confidence, reasons[r]});
            }
            i = end;
        }
    }
    std::sort(a.doubtful.begin(), a.doubtful.end(), [](const Region& x, const Region& y) { return x.from < y.from; });
}

Verification measure(const BeatTrackResult& tracking, double targetBpm, const TimeGrid* grid = nullptr) {
    const double period = 60.0 / targetBpm;
    std::vector<double> times, errors, absErrors;
    for (const auto& b : tracking.beats) {
        if (b.weight < 0.5) continue;
        const double e = grid ? b.time - grid->seconds(std::round(grid->beat(b.time))) : b.time - std::round(b.time / period) * period;
        times.push_back(b.time);
        errors.push_back(e);
        absErrors.push_back(std::abs(e) * 1000.0);
    }
    Verification v;
    v.beats = static_cast<int>(times.size());
    if (v.beats < 2) return v;
    double mt = 0, me = 0;
    for (std::size_t i = 0; i < times.size(); ++i) {
        mt += times[i];
        me += errors[i];
        v.meanErrorMs += absErrors[i];
    }
    mt /= v.beats;
    me /= v.beats;
    v.meanErrorMs /= v.beats;
    double num = 0, den = 0;
    for (std::size_t i = 0; i < times.size(); ++i) {
        num += (times[i] - mt) * (errors[i] - me);
        den += (times[i] - mt) * (times[i] - mt);
    }
    v.measuredBpm = targetBpm * (1.0 - (den > 0 ? num / den : 0.0));
    v.driftBpm = v.measuredBpm - targetBpm;
    std::sort(absErrors.begin(), absErrors.end());
    v.medianErrorMs = absErrors[absErrors.size() / 2];
    v.maxErrorMs = absErrors.back();
    return v;
}

} // namespace

Conformer::Conformer() : Conformer(std::make_unique<DpBeatTracker>(), std::make_unique<SignalsmithStretcher>()) {}

Conformer::Conformer(std::unique_ptr<BeatTracker> tracker, std::unique_ptr<Stretcher> stretcher)
    : tracker_(std::move(tracker)), stretcher_(std::move(stretcher)) {}

Analysis Conformer::analyze(const AudioBuffer& audio, const TrackOptions& options, double tightness, const Job& job) {
    job.check();
    validate(audio);
    if (options.hintBpm) validateBpm(*options.hintBpm, "La pista de BPM");

    Analysis a;
    a.tracking = tracker_->track(audio, options, job);
    a.map = TempoMap::fit(a.tracking.beats, tightness);
    a.firstAudible = firstAudibleTime(audio);

    const auto& beats = a.tracking.beats;
    bool found = false;
    for (std::size_t i = 0; i < beats.size(); ++i) {
        if (beats[i].weight <= 0) continue;
        if (!found) a.firstBeat = static_cast<double>(i);
        found = true;
        a.lastBeat = static_cast<double>(i);
    }

    // Tempo del mapa en ventanas de 4 beats (solo para informar; no supone ningun compas).
    const auto& times = a.map.beatTimes();
    const auto span = static_cast<std::size_t>(std::min(4.0, a.lastBeat - a.firstBeat));
    std::vector<double> bpms;
    for (auto i = static_cast<std::size_t>(a.firstBeat); i + span <= static_cast<std::size_t>(a.lastBeat); ++i)
        bpms.push_back(60.0 * static_cast<double>(span) / (times[i + span] - times[i]));
    std::sort(bpms.begin(), bpms.end());
    a.minBpm = bpms.front();
    a.maxBpm = bpms.back();
    a.medianBpm = bpms[bpms.size() / 2];

    std::vector<int> position;
    const auto q = downbeatsOf(a.tracking);
    if (!q.empty()) {
        auto bars = estimateBars(q);
        a.beatsPerBar = bars.beatsPerBar;
        a.barPhase = bars.phase;
        a.barConfidence = bars.confidence;
        position = std::move(bars.position);
    }
    assessConfidence(a, audio.duration(), position);
    return a;
}

WarpPlan Conformer::plan(const Analysis& analysis, const AudioBuffer& audio, const ConformOptions& options) {
    validateBpm(options.targetBpm, "El BPM destino");
    const bool automatic = options.beatsPerBar == kAutoBeatsPerBar;
    if (!automatic && (options.beatsPerBar < 1 || options.beatsPerBar > 32))
        throw Error("beats-per-bar debe estar entre 1 y 32");
    if (std::abs(options.downbeatOffset) > 64) throw Error("downbeat-offset debe estar entre -64 y 64");

    WarpPlan p;
    p.targetBpm = options.targetBpm;
    p.beatsPerBar = automatic ? 4 : options.beatsPerBar;
    // Beat que cae en linea de compas: un primer tiempo detectado, o el primer beat con onset.
    double anchor = analysis.firstBeat;
    const auto q = downbeatsOf(analysis.tracking);
    if (!q.empty()) {
        const auto bars = estimateBars(q, automatic ? 0 : options.beatsPerBar);
        p.beatsPerBar = bars.beatsPerBar;
        const int size = bars.beatsPerBar;
        const int shift = (bars.phase - static_cast<int>(std::llround(anchor)) % size + size) % size;
        anchor += shift;
    }
    p.firstBeat = anchor + options.downbeatOffset;
    // Compases completos necesarios para que quepa lo que suena antes (anacrusa incluida).
    // Se toleran 0.02 beats (~10 ms) para no anadir un compas por un ataque algo adelantado.
    const double before = p.firstBeat - analysis.map.beatAt(analysis.firstAudible);
    const double bar = p.beatsPerBar;
    p.leadBeats = std::max(0.0, std::ceil((before - 0.02) / bar)) * bar;
    const double endBeats = analysis.map.beatAt(audio.duration()) - p.firstBeat + p.leadBeats;
    const double seconds = endBeats * 60.0 / p.targetBpm;
    if (!(seconds > 0 && seconds < audio.duration() * 4 + 60)) throw Error("El mapa de tempo resultante no es valido");
    p.outputFrames = static_cast<std::size_t>(std::llround(seconds * audio.sampleRate));
    return p;
}

Verification Conformer::verify(const BeatTrackResult& detected, double targetBpm) {
    validateBpm(targetBpm, "El BPM destino");
    return measure(detected, targetBpm);
}

Verification Conformer::verify(const BeatTrackResult& detected, const TimeGrid& grid) {
    validateBpm(grid.bpm(), "El BPM destino");
    return measure(detected, grid.bpm(), grid.singleTempo() ? nullptr : &grid);
}

AudioBuffer Conformer::render(const AudioBuffer& audio, const Analysis& analysis, const WarpPlan& p, const Job& job) {
    const double sr = audio.sampleRate;
    const double beatsPerSample = p.targetBpm / 60.0 / sr;
    const bool steady = p.grid.empty() || p.grid.singleTempo();
    const auto position = [&](double outputSample) {
        const double beat = steady ? outputSample * beatsPerSample : p.grid.beat(outputSample / sr);
        return analysis.map.timeAt(beat - p.leadBeats + p.firstBeat) * sr;
    };
    return stretcher_->warp(audio, p.outputFrames, position, job);
}

ConformResult Conformer::conform(const AudioBuffer& audio, const ConformOptions& options, const Job& job) {
    validateBpm(options.targetBpm, "El BPM destino");
    TrackOptions track;
    track.hintBpm = options.hintBpm;
    track.octaveRef = options.targetBpm;

    ConformResult r;
    r.analysis = analyze(audio, track, options.tightness, job.slice(0.0, 0.4));
    {   // Los primeros tiempos fiables mandan sobre el conteo (no se corta ni se anade audio).
        const auto q = downbeatsOf(r.analysis.tracking);
        if (!q.empty()) {
            const int size = options.beatsPerBar == kAutoBeatsPerBar ? r.analysis.beatsPerBar : options.beatsPerBar;
            anchorBars(r.analysis, size);
        }
    }
    r.plan = plan(r.analysis, audio, options);
    r.audio = render(audio, r.analysis, r.plan, job.slice(0.4, options.verify ? 0.85 : 1.0));
    if (options.verify) {
        TrackOptions check;
        check.hintBpm = options.targetBpm;
        check.compare = false;
        const auto v = measure(tracker_->track(r.audio, check, job.slice(0.85, 1.0)), options.targetBpm);
        r.verification = v;
    }
    job.report(1.0);
    return r;
}

} // namespace pipo
