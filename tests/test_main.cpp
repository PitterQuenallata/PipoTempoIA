// Pruebas contra la verdad conocida del generador. La salida se mide con un localizador de
// clicks propio (independiente del BeatTracker de la libreria).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "Synth.h"
#include "pipo/Bars.h"
#include "pipo/Conformer.h"
#include "pipo/NeuralTracker.h"
#include "pipo/SignalsmithStretcher.h"
#include "pipo/WavIO.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? "ok" : "FALLO", what.c_str());
    if (!ok) ++failures;
}

// Instante del click mas proximo a `near`: centro de energia del pico de la senal
// pasa-altos, en una ventana de +-radius. Devuelve NaN si no hay nada.
double locateClick(const std::vector<float>& x, double sr, double near, double radius) {
    const auto n = static_cast<std::ptrdiff_t>(x.size());
    const auto a = std::max<std::ptrdiff_t>(2, static_cast<std::ptrdiff_t>((near - radius) * sr));
    const auto b = std::min(n - 1, static_cast<std::ptrdiff_t>((near + radius) * sr));
    const auto energy = [&](std::ptrdiff_t i) {
        const double d = x[static_cast<std::size_t>(i)] - 2.0 * x[static_cast<std::size_t>(i - 1)] + x[static_cast<std::size_t>(i - 2)];
        return d * d;
    };
    double best = 0;
    std::ptrdiff_t at = -1;
    for (auto i = a; i < b; ++i)
        if (energy(i) > best) {
            best = energy(i);
            at = i;
        }
    if (at < 0 || best < 1e-3) return std::numeric_limits<double>::quiet_NaN();
    double sum = 0, moment = 0;
    const auto w = static_cast<std::ptrdiff_t>(0.004 * sr);
    for (auto i = std::max<std::ptrdiff_t>(2, at - w); i < std::min(n, at + w); ++i) {
        sum += energy(i);
        moment += energy(i) * static_cast<double>(i);
    }
    return moment / sum / sr;
}

struct Errors {
    double medianMs = 0, maxMs = 0, slopeMsPerMin = 0;
    int measured = 0, missing = 0;
    double firstOutputBeat = 0; // en beats desde el inicio del archivo
};

// Error de cada beat verdadero en la salida respecto a la rejilla (excluye 2 beats por borde).
Errors measureGrid(const pipo::AudioBuffer& source, const pipo::AudioBuffer& out, const std::vector<double>& truth,
                   double bpm, double roughLead) {
    const double period = 60.0 / bpm;
    const auto& x = out.channels[0];
    // Sesgo del propio localizador, medido en la fuente.
    const double bias = locateClick(source.channels[0], source.sampleRate, truth[4], 0.02) - truth[4];

    Errors e;
    e.firstOutputBeat = roughLead;
    std::vector<double> times, errors;
    for (std::size_t i = 2; i + 2 < truth.size(); ++i) {
        const double expected = (roughLead + static_cast<double>(i)) * period;
        const double found = locateClick(x, out.sampleRate, expected, 0.45 * period);
        if (std::isnan(found)) {
            ++e.missing;
            continue;
        }
        times.push_back(expected);
        errors.push_back((found - bias - expected) * 1000.0);
    }
    e.measured = static_cast<int>(errors.size());
    if (errors.size() < 2) return e;
    double mt = 0, me = 0;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        mt += times[i];
        me += errors[i];
    }
    mt /= static_cast<double>(errors.size());
    me /= static_cast<double>(errors.size());
    double num = 0, den = 0;
    std::vector<double> abs;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        num += (times[i] - mt) * (errors[i] - me);
        den += (times[i] - mt) * (times[i] - mt);
        abs.push_back(std::abs(errors[i]));
    }
    e.slopeMsPerMin = num / den * 60.0;
    std::sort(abs.begin(), abs.end());
    e.medianMs = abs[abs.size() / 2];
    e.maxMs = abs.back();
    return e;
}

void checkErrors(const char* name, const Errors& e, int beatsPerBar) {
    std::printf("RESULTADO %-22s beats=%d mediana=%.3f ms max=%.3f ms pendiente=%+.4f ms/min primer_beat=%.0f\n", name,
                e.measured, e.medianMs, e.maxMs, e.slopeMsPerMin, e.firstOutputBeat);
    check(e.missing == 0, "no falta ningun click en la salida");
    check(e.medianMs <= 5.0, "error mediano <= 5 ms");
    check(e.maxMs <= 15.0, "error maximo <= 15 ms");
    check(std::abs(e.slopeMsPerMin) < 1.0, "|pendiente| < 1 ms/min");
    check(std::fmod(e.firstOutputBeat, beatsPerBar) == 0.0, "el primer beat cae en linea de compas");
}

// Numero de beat de rejilla donde ha caido el primer beat verdadero. Se toma del plan (y se
// verifica despues con el audio: si fuera erroneo, los clicks no apareceran en su sitio).
double leadOf(const pipo::WarpPlan& plan, const pipo::Analysis& a, const std::vector<double>& truth) {
    return plan.leadBeats + std::round(a.map.beatAt(truth[0]) - plan.firstBeat);
}

void runClicks(const char* name, const synth::TempoCurve& curve, double duration, double sr, int channels,
               double target, double firstBeat) {
    const auto truth = synth::beatTimes(curve, firstBeat, duration);
    const auto audio = synth::clickTrack(truth, duration, sr, channels);
    pipo::ConformOptions options;
    options.targetBpm = target;
    pipo::Conformer conformer;
    const auto r = conformer.conform(audio, options);
    check(r.audio.numChannels() == channels && r.audio.sampleRate == sr, "conserva canales y frecuencia de muestreo");
    checkErrors(name, measureGrid(audio, r.audio, truth, target, leadOf(r.plan, r.analysis, truth)), 4);
    for (int c = 1; c < channels; ++c) {
        double diff = 0;
        for (std::size_t i = 0; i < r.audio.frames(); ++i)
            diff = std::max(diff, static_cast<double>(std::abs(r.audio.channels[static_cast<std::size_t>(c)][i] - r.audio.channels[0][i])));
        check(diff < 0.02, "canales identicos siguen alineados (dif. max " + std::to_string(diff) + ")");
    }
    if (r.verification)
        std::printf("  verificacion interna: mediana %.2f ms, max %.2f ms, deriva %+.5f BPM\n",
                    r.verification->medianErrorMs, r.verification->maxErrorMs, r.verification->driftBpm);
}

void testDrift() { runClicks("deriva_3min", {}, 180, 44100, 2, 111, 0.37); }

void testStep() {
    synth::TempoCurve c;
    c.step = true;
    runClicks("salto_110.343_111", c, 180, 48000, 2, 111, 0.2);
}

void testStepLarge() {
    synth::TempoCurve c;
    c.step = true;
    c.startBpm = 106;
    c.midBpm = 114;
    runClicks("salto_106_114", c, 120, 44100, 1, 111, 0.2);
}

void testFormat(double sr, int channels) {
    const std::string name = "deriva_" + std::to_string(static_cast<int>(sr)) + "_" + std::to_string(channels) + "ch";
    runClicks(name.c_str(), {}, 60, sr, channels, 111, 1.3);
}

void testIdentity() {
    synth::TempoCurve c;
    c.startBpm = c.midBpm = c.endBpm = 111;
    const auto truth = synth::beatTimes(c, 0.0, 90);
    const auto audio = synth::clickTrack(truth, 90, 44100, 1);
    pipo::ConformOptions options;
    options.targetBpm = 111;
    pipo::Conformer conformer;
    const auto r = conformer.conform(audio, options);
    check(r.plan.leadBeats == 0, "no se anade ni se recorta compas");
    double worst = 0;
    for (double t = 0; t < 89; t += 0.05) {
        const double mapped = (r.analysis.map.beatAt(t) - r.plan.firstBeat + r.plan.leadBeats) * 60.0 / 111.0;
        worst = std::max(worst, std::abs(mapped - t) * 1000.0);
    }
    std::printf("RESULTADO identidad: desviacion maxima del mapa %.3f ms, duracion %.4f -> %.4f s\n", worst,
                audio.duration(), r.audio.duration());
    check(worst <= 2.0, "mapa practicamente identidad (<= 2 ms)");
    check(std::abs(r.audio.duration() - audio.duration()) < 0.005, "misma duracion (+-5 ms)");
    checkErrors("identidad", measureGrid(audio, r.audio, truth, 111, leadOf(r.plan, r.analysis, truth)), 4);
}

// Compases distintos de 4: hay sonido (ruido leve) antes del primer beat, asi que debe
// anadirse exactamente el numero de compases completos necesario para contenerlo.
void testBars(int beatsPerBar) {
    const auto truth = synth::beatTimes({}, 2.1, 60); // ~3.9 beats antes del primero
    auto audio = synth::clickTrack(truth, 60, 44100, 1);
    std::uint32_t state = 5;
    for (auto& v : audio.channels[0]) {
        state = state * 1664525u + 1013904223u;
        v += static_cast<float>(((state >> 8) / 8388608.0 - 1.0) * 0.006);
    }
    pipo::ConformOptions options;
    options.targetBpm = 111;
    options.beatsPerBar = beatsPerBar;
    pipo::Conformer conformer;
    const auto r = conformer.conform(audio, options);
    const double expected = std::ceil(2.1 * 110.343 / 60 / beatsPerBar) * beatsPerBar;
    const double lead = leadOf(r.plan, r.analysis, truth);
    check(lead == expected, "primer beat en el beat " + std::to_string(expected) + " (obtenido " + std::to_string(lead) + ")");
    const std::string name = "compas_de_" + std::to_string(beatsPerBar);
    checkErrors(name.c_str(), measureGrid(audio, r.audio, truth, 111, lead), beatsPerBar);
}

// Frecuencia media de una sinusoide por cruces por cero interpolados.
double frequency(const std::vector<float>& x, double sr, double from, double to) {
    double first = -1, last = -1;
    int cycles = -1;
    for (auto i = static_cast<std::size_t>(from * sr) + 1; i < static_cast<std::size_t>(to * sr); ++i)
        if (x[i - 1] < 0 && x[i] >= 0) {
            last = static_cast<double>(i - 1) + x[i - 1] / static_cast<double>(x[i - 1] - x[i]);
            if (first < 0) first = last;
            ++cycles;
        }
    return cycles * sr / (last - first);
}

void testPitch() {
    for (double sr : {44100.0, 48000.0}) {
        pipo::AudioBuffer sine(1, static_cast<std::size_t>(60 * sr), sr);
        for (std::size_t i = 0; i < sine.frames(); ++i)
            sine.channels[0][i] = static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 440.0 * static_cast<double>(i) / sr));
        // Mapa de tempo con deriva: el seno no tiene beats, se aplica directamente.
        const auto truth = synth::beatTimes({}, 0.0, 60);
        pipo::Analysis a;
        a.map = pipo::TempoMap::fromBeatTimes(truth);
        pipo::ConformOptions options;
        for (double target : {111.0, 116.0}) {
            options.targetBpm = target;
            pipo::Conformer conformer;
            const auto plan = pipo::Conformer::plan(a, sine, options);
            const auto out = conformer.render(sine, a, plan);
            double worst = 0;
            const double mean = frequency(out.channels[0], sr, 1.0, out.duration() - 1.0);
            for (double t = 1; t + 4 < out.duration() - 1; t += 4)
                worst = std::max(worst, std::abs(1200 * std::log2(frequency(out.channels[0], sr, t, t + 4) / 440.0)));
            const double cents = 1200 * std::log2(mean / 440.0);
            std::printf("RESULTADO tono %.0f Hz destino %.0f: media %+.4f cents, peor tramo de 4 s %.4f cents\n", sr, target, cents, worst);
            check(std::abs(cents) <= 1.0 && worst <= 1.0, "440 Hz +- 1 cent");
        }
    }
}

// Caso dificil: el detector solo ve la musica; el mismo mapa se aplica a una pista de
// clicks en los instantes verdaderos, que es lo que se mide.
void testHard(const char* name, std::uint32_t seed, double sr, double first, int intro) {
    const auto truth = synth::beatTimes({}, first, 180);
    const auto music = synth::band(truth, 180, sr, intro, seed);
    const auto markers = synth::clickTrack(truth, 180, sr, 2);
    pipo::ConformOptions options;
    options.targetBpm = 111;
    pipo::Conformer conformer;
    const auto r = conformer.conform(music, options);
    const auto warped = conformer.render(markers, r.analysis, r.plan);
    std::printf("  %s: BPM %.3f (%.3f..%.3f)\n", name, r.analysis.medianBpm, r.analysis.minBpm, r.analysis.maxBpm);
    checkErrors(name, measureGrid(markers, warped, truth, 111, leadOf(r.plan, r.analysis, truth)), 4);
}

// Un detector con jitter, fallos y valores atipicos no debe traducirse en bamboleo.
void testJitterMap() {
    const auto truth = synth::beatTimes({}, 0.5, 180);
    std::uint32_t state = 99;
    const auto random = [&] {
        state = state * 1664525u + 1013904223u;
        return (state >> 8) / 16777216.0;
    };
    std::vector<pipo::Beat> beats;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        pipo::Beat b{truth[i] + (random() - 0.5) * 0.016, 1.0};
        if (i % 17 == 5) b.weight = 0;           // beats perdidos
        if (i % 41 == 9) b.time += 0.09;         // atipicos
        if (i >= 100 && i < 116) b.weight = 0;   // hueco largo
        beats.push_back(b);
    }
    const auto map = pipo::TempoMap::fit(beats, 0.5);
    double worst = 0;
    std::vector<double> abs;
    for (std::size_t i = 2; i + 2 < truth.size(); ++i) abs.push_back(std::abs(map.beatTimes()[i] - truth[i]) * 1000);
    std::sort(abs.begin(), abs.end());
    worst = abs.back();
    std::printf("RESULTADO mapa_con_jitter (+-8 ms): mediana %.3f ms, max %.3f ms\n", abs[abs.size() / 2], worst);
    check(abs[abs.size() / 2] <= 2.0, "mediana <= 2 ms");
    check(worst <= 6.0, "maximo <= 6 ms (suaviza el jitter)");
}

// --- Posprocesado de la red, con activaciones artificiales (no necesita modelo) ---

pipo::Activations activations(const std::vector<double>& peaks, const std::vector<double>& downbeats, double duration) {
    pipo::Activations a;
    a.beat.assign(static_cast<std::size_t>(duration * 50), -8.0f);
    a.downbeat = a.beat;
    const auto put = [&](std::vector<float>& x, double t, float value) {
        const auto i = static_cast<std::ptrdiff_t>(std::llround(t * 50));
        for (std::ptrdiff_t k = -1; k <= 1; ++k)
            if (i + k >= 0 && i + k < static_cast<std::ptrdiff_t>(x.size()))
                x[static_cast<std::size_t>(i + k)] = std::max(x[static_cast<std::size_t>(i + k)], k ? value - 3 : value);
    };
    for (double t : peaks) put(a.beat, t, 4);
    for (double t : downbeats) put(a.downbeat, t, 3);
    return a;
}

// Cada beat verdadero debe tener el suyo (+-40 ms) y no puede sobrar ninguno en medio.
void checkSequence(const char* name, const std::vector<double>& truth, const pipo::Activations& a, double bpm) {
    pipo::TrackOptions options;
    options.octaveRef = bpm;
    const auto r = pipo::decodeActivations(a, {}, 44100, nullptr, options);
    std::size_t first = 0;
    while (first + 1 < r.beats.size() && r.beats[first].time < truth.front() - 0.1) ++first;
    int missing = 0, slips = 0;
    double worst = 0;
    std::size_t expected = first;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        std::size_t best = 0;
        for (std::size_t k = 0; k < r.beats.size(); ++k)
            if (std::abs(r.beats[k].time - truth[i]) < std::abs(r.beats[best].time - truth[i])) best = k;
        const double error = std::abs(r.beats[best].time - truth[i]);
        if (error > 0.04) ++missing;
        else worst = std::max(worst, error);
        if (i && best != expected + 1) ++slips;
        expected = best;
    }
    std::printf("RESULTADO %-18s beats=%zu verdad=%zu sin_pareja=%d saltos_de_cuenta=%d max=%.1f ms\n", name, r.beats.size(),
                truth.size(), missing, slips, worst * 1000);
    check(missing == 0, "todos los beats a +-40 ms");
    check(slips == 0, "numeracion consecutiva (sin beats de mas ni de menos)");
}

void testPostHalfFull() {
    const auto truth = synth::beatTimes({}, 0.5, 120);
    std::vector<double> peaks;
    for (std::size_t i = 0; i < truth.size(); ++i) // tramos alternos a mitad de pulso
        if ((i / 40) % 2 == 0 || i % 2 == 0) peaks.push_back(truth[i]);
    checkSequence("mitad_y_completo", truth, activations(peaks, {}, 120), 111);
}

void testPostDuplicates() {
    const auto truth = synth::beatTimes({}, 0.5, 120);
    std::vector<double> peaks;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        peaks.push_back(truth[i]);
        if (i % 5 == 2) peaks.push_back(truth[i] + (i % 2 ? 0.08 : -0.08));
    }
    auto a = activations(truth, {}, 120);
    for (double t : peaks) { // los dobles son mas debiles
        const auto i = static_cast<std::size_t>(std::llround(t * 50));
        if (i < a.beat.size() && a.beat[i] < 0) a.beat[i] = 1.5f;
    }
    checkSequence("duplicados", truth, a, 111);
}

void testPostGaps() {
    const auto truth = synth::beatTimes({}, 0.5, 120);
    std::vector<double> peaks;
    for (std::size_t i = 0; i < truth.size(); ++i)
        if (i % 13 != 7 && !(i >= 60 && i < 76)) peaks.push_back(truth[i]);
    checkSequence("huecos", truth, activations(peaks, {}, 120), 111);
}

void testPostStep() {
    synth::TempoCurve curve;
    curve.step = true;
    curve.startBpm = 104;
    curve.midBpm = 118;
    const auto truth = synth::beatTimes(curve, 0.5, 120);
    checkSequence("salto_104_118", truth, activations(truth, {}, 120), 111);
}

void testPostBars() {
    const auto sequence = [](const std::vector<int>& lengths) {
        std::vector<double> q;
        for (int n : lengths)
            for (int i = 0; i < n; ++i) q.push_back(i == 0 ? 0.95 : 0.03);
        return q;
    };
    for (int n : {3, 4, 6}) {
        auto q = sequence(std::vector<int>(30, n));
        q.insert(q.begin(), {0.03, 0.03}); // anacrusa de dos beats
        for (std::size_t i = static_cast<std::size_t>(n) * 7 + 2; i < q.size(); i += static_cast<std::size_t>(n) * 11)
            q[i] = 0.05; // algun primer tiempo sin detectar
        const auto r = pipo::estimateBars(q);
        check(r.beatsPerBar == n && r.phase == 2 % n && r.confidence > 0.8, "compas de " + std::to_string(n) + " y su fase");
    }
    // Un compas de 2/4 intercalado: sigue siendo 4/4, gana la fase mayoritaria y se ve el cambio.
    auto lengths = std::vector<int>(20, 4);
    lengths.push_back(2);
    lengths.insert(lengths.end(), 10, 4);
    const auto r = pipo::estimateBars(sequence(lengths));
    check(r.beatsPerBar == 4 && r.phase == 0, "4/4 con un compas de 2/4: fase mayoritaria");
    check(r.position[80] == 0 && r.position[82] == 0 && r.position[86] == 0, "la numeracion sigue al compas irregular");
    const auto forced = pipo::estimateBars(sequence(std::vector<int>(20, 4)), 8);
    check(forced.beatsPerBar == 8, "beats por compas forzados");
}

#ifdef PIPO_TEST_MODEL
// --- Motor de IA de extremo a extremo, con primeros tiempos conocidos ---

struct AiRun {
    std::vector<double> truth;
    std::vector<int> position;
    pipo::ConformResult result;
    double lead = 0;
    pipo::AudioBuffer markers, warped;
};

// El detector solo ve la musica; el mismo mapa se aplica a clicks en los instantes verdaderos.
AiRun runAi(const std::vector<int>& position, int silentFrom = -1, int silentTo = -1) {
    AiRun run;
    const double duration = 100;
    run.truth = synth::beatTimes({}, 0.6, duration);
    run.position = position;
    run.position.resize(run.truth.size(), 0);
    const auto music = synth::bars(run.truth, run.position, duration, 44100, 11, silentFrom, silentTo);
    pipo::Conformer conformer(std::make_unique<pipo::AiBeatTracker>(pipo::makeBeatThisModel(PIPO_TEST_MODEL)),
                              std::make_unique<pipo::SignalsmithStretcher>());
    pipo::ConformOptions options;
    options.targetBpm = 111;
    options.verify = false;
    run.result = conformer.conform(music, options);
    run.markers = synth::clickTrack(run.truth, duration, 44100, 1);
    run.warped = conformer.render(run.markers, run.result.analysis, run.result.plan);
    run.lead = leadOf(run.result.plan, run.result.analysis, run.truth);
    const auto& a = run.result.analysis;
    std::printf("  motor %s, BPM %.3f, compas %d (conf %.2f), primer beat en el %.0f, sesgo %.1f ms\n",
                a.tracking.engine.c_str(), a.medianBpm, run.result.plan.beatsPerBar, a.barConfidence, run.lead,
                a.tracking.snapBiasMs);
    for (const auto& d : a.doubtful) std::printf("  dudoso %.1f-%.1f s: %s (%.2f)\n", d.from, d.to, d.reason.c_str(), d.confidence);
    return run;
}

// Primeros tiempos verdaderos (indices [from, to)) que caen en linea de compas.
void checkDownbeats(const AiRun& run, std::size_t from, std::size_t to) {
    const int size = run.result.plan.beatsPerBar;
    int total = 0, onLine = 0;
    for (std::size_t i = from; i < std::min(to, run.truth.size() - 2); ++i)
        if (run.position[i] == 0) {
            ++total;
            onLine += static_cast<int>(run.lead + static_cast<double>(i)) % size == 0;
        }
    check(total > 0 && onLine == total,
          "primeros tiempos en linea de compas: " + std::to_string(onLine) + "/" + std::to_string(total));
}

std::vector<int> positions(int pickup, int size) {
    std::vector<int> p;
    for (int i = 0; i < 400; ++i) p.push_back(((i - pickup) % size + size) % size);
    return p;
}

void testAiBars(const char* name, int pickup, int size) {
    const auto run = runAi(positions(pickup, size));
    check(run.result.plan.beatsPerBar == size, "beats por compas = " + std::to_string(size));
    check(run.lead >= 0, "la anacrusa se conserva");
    checkDownbeats(run, 0, run.truth.size());
    // Mismos criterios que el resto de pruebas (el primer beat es el de la anacrusa).
    auto e = measureGrid(run.markers, run.warped, run.truth, 111, run.lead);
    e.firstOutputBeat = run.lead + pickup;
    checkErrors(name, e, size);
}

void testAiInsert() {
    std::vector<int> p;
    for (int bar = 0; p.size() < 400; ++bar)
        for (int i = 0; i < (bar == 30 ? 2 : 4); ++i) p.push_back(i);
    const auto run = runAi(p);
    check(run.result.plan.beatsPerBar == 4, "sigue siendo 4/4");
    checkDownbeats(run, 0, 120); // antes del 2/4
    checkErrors("ia_compas_2_4", measureGrid(run.markers, run.warped, run.truth, 111, run.lead), 4);
    bool flagged = false;
    for (const auto& d : run.result.analysis.doubtful)
        flagged = flagged || (d.reason == "compas irregular" && std::abs(d.from - run.truth[121]) < 5);
    check(flagged, "se avisa del compas irregular donde empieza");
}

void testAiPulseless() {
    const auto run = runAi(positions(0, 4), 64, 112);
    const double from = run.truth[64], to = run.truth[112];
    double inside = 0, outside = 0;
    int in = 0, out = 0;
    for (const auto& s : run.result.analysis.sections) {
        if (s.from >= from && s.to <= to) inside += s.confidence, ++in;
        else if (s.to <= from || s.from >= to) outside += s.confidence, ++out;
    }
    inside /= std::max(in, 1);
    outside /= std::max(out, 1);
    std::printf("RESULTADO sin_pulso: confianza dentro %.2f, fuera %.2f\n", inside, outside);
    check(in > 0 && inside < 0.5 * outside, "la confianza cae en el tramo sin pulso");
    bool flagged = false;
    for (const auto& d : run.result.analysis.doubtful) flagged = flagged || (d.from < to - 5 && d.to > from + 5);
    check(flagged, "el tramo sin pulso aparece como dudoso");
}
#endif

void testMissingModel() {
    try {
        pipo::makeBeatThisModel("no_existe.onnx");
        check(false, "modelo inexistente: no lanzo error");
    } catch (const pipo::Error& e) {
        check(std::strlen(e.what()) > 0, std::string("modelo inexistente -> ") + e.what());
    }
}

template <class F>
void expectError(const std::string& what, F&& f) {
    try {
        f();
        check(false, what + ": no lanzo error");
    } catch (const pipo::Error& e) {
        check(std::strlen(e.what()) > 0, what + " -> \"" + e.what() + "\"");
    }
}

void testErrors() {
    pipo::Conformer conformer;
    pipo::ConformOptions options;
    options.targetBpm = 111;
    const auto run = [&](const pipo::AudioBuffer& a) { conformer.conform(a, options); };
    expectError("vacio", [&] { run(pipo::AudioBuffer(1, 0, 44100)); });
    expectError("una muestra", [&] { run(pipo::AudioBuffer(2, 1, 44100)); });
    expectError("100 ms", [&] { run(synth::clickTrack({0.01}, 0.1, 44100, 1)); });
    expectError("silencio 30 s", [&] { run(pipo::AudioBuffer(2, 44100 * 30, 44100)); });
    pipo::AudioBuffer dc(1, 44100 * 10, 44100);
    std::fill(dc.channels[0].begin(), dc.channels[0].end(), 0.5f);
    expectError("continua sin pulso", [&] { run(dc); });
    expectError("un solo click", [&] { run(synth::clickTrack({5.0}, 10, 44100, 1)); });
    auto nan = synth::clickTrack(synth::beatTimes({}, 0.1, 10), 10, 44100, 1);
    nan.channels[0][100] = std::numeric_limits<float>::quiet_NaN();
    expectError("NaN", [&] { run(nan); });
    const auto good = synth::clickTrack(synth::beatTimes({}, 0.1, 10), 10, 44100, 1);
    options.targetBpm = 0;
    expectError("BPM 0", [&] { run(good); });
    options.targetBpm = 111;
    options.beatsPerBar = 0;
    expectError("beats-per-bar 0", [&] { run(good); });
}

void testCancel() {
    const auto audio = synth::clickTrack(synth::beatTimes({}, 0.1, 30), 30, 44100, 2);
    pipo::Conformer conformer;
    pipo::ConformOptions options;
    options.targetBpm = 111;
    for (double at : {0.0, 0.2, 0.6, 0.9}) {
        std::atomic<bool> cancel{false};
        pipo::Job job;
        job.cancel = &cancel;
        job.progress = [&](double p) {
            if (p >= at) cancel = true;
        };
        bool cancelled = false;
        try {
            conformer.conform(audio, options, job);
        } catch (const pipo::Cancelled&) {
            cancelled = true;
        }
        check(cancelled, "cancelacion al " + std::to_string(at));
    }
    double previous = 0;
    bool monotonic = true;
    pipo::Job job;
    job.progress = [&](double p) {
        monotonic = monotonic && p >= previous - 1e-9 && p <= 1 + 1e-9;
        previous = p;
    };
    conformer.conform(audio, options, job);
    check(monotonic && previous == 1.0, "progreso monotono hasta 1");
}

void testWav(const std::filesystem::path& dir) {
    auto audio = synth::clickTrack({0.1, 0.5}, 1.0, 48000, 2);
    for (std::size_t i = 0; i < audio.frames(); ++i) audio.channels[1][i] *= -0.5f;
    for (auto format : {pipo::WavFormat::Pcm24, pipo::WavFormat::Float32}) {
        const auto path = dir / "roundtrip.wav";
        pipo::writeWav(path, audio, format);
        const auto back = pipo::readWav(path);
        bool same = back.numChannels() == 2 && back.frames() == audio.frames() && back.sampleRate == 48000;
        for (int c = 0; same && c < 2; ++c)
            for (std::size_t i = 0; i < audio.frames(); ++i)
                same = same && std::abs(back.channels[static_cast<std::size_t>(c)][i] - audio.channels[static_cast<std::size_t>(c)][i]) < 2e-7f;
        check(same, format == pipo::WavFormat::Pcm24 ? "ida y vuelta 24 bit" : "ida y vuelta float");
    }
    expectError("archivo inexistente", [&] { pipo::readWav(dir / "no_existe.wav"); });
}

} // namespace

int main(int argc, char** argv) {
    const std::string name = argc > 1 ? argv[1] : "";
    const std::filesystem::path dir = argc > 2 ? argv[2] : ".";
    try {
        if (name == "drift") testDrift();
        else if (name == "step") testStep();
        else if (name == "step_large") testStepLarge();
        else if (name == "identity") testIdentity();
        else if (name == "pitch") testPitch();
        else if (name == "format_44100_1") testFormat(44100, 1);
        else if (name == "format_44100_2") testFormat(44100, 2);
        else if (name == "format_48000_1") testFormat(48000, 1);
        else if (name == "format_48000_2") testFormat(48000, 2);
        else if (name == "hard_intro16") testHard("banda_intro_16", 1, 44100, 0.62, 16);
        else if (name == "hard_48k") testHard("banda_48k", 7, 48000, 0.05, 8);
        else if (name == "hard_intro32") testHard("banda_intro_32", 23, 44100, 1.9, 32);
        else if (name == "bars_3") testBars(3);
        else if (name == "bars_5") testBars(5);
        else if (name == "bars_6") testBars(6);
        else if (name == "jitter_map") testJitterMap();
        else if (name == "errors") testErrors();
        else if (name == "cancel") testCancel();
        else if (name == "wav") testWav(dir);
        else if (name == "post_halffull") testPostHalfFull();
        else if (name == "post_duplicates") testPostDuplicates();
        else if (name == "post_gaps") testPostGaps();
        else if (name == "post_step") testPostStep();
        else if (name == "post_bars") testPostBars();
        else if (name == "missing_model") testMissingModel();
#ifdef PIPO_TEST_MODEL
        else if (name == "ai_44_pickup") testAiBars("ia_4_4_anacrusa", 1, 4);
        else if (name == "ai_34") testAiBars("ia_3_4", 0, 3);
        else if (name == "ai_insert24") testAiInsert();
        else if (name == "ai_pulseless") testAiPulseless();
#endif
        else if (name == "make_cli_input")
            pipo::writeWav(dir / "cli_in.wav", synth::band(synth::beatTimes({}, 0.4, 60), 60, 44100, 8, 3), pipo::WavFormat::Pcm24);
        else {
            std::puts("prueba desconocida");
            return 2;
        }
    } catch (const std::exception& e) {
        std::printf("  [FALLO] excepcion: %s\n", e.what());
        return 1;
    }
    return failures ? 1 : 0;
}
