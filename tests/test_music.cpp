// Acordes, compas y "completar compases". Uso: pipo_music_tests <caso>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "Synth.h"
#include "pipo/BarFix.h"
#include "pipo/Harmony.h"
#include "pipo/Metre.h"

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? "ok" : "FALLO", what.c_str());
    if (!ok) ++failures;
}

// --- Acordes (casos de PipoEdit core/tests/test_harmony.cpp) ---

struct Ch {
    int root, q;
};
const std::vector<std::vector<int>> kQ{{0, 4, 7}, {0, 3, 7}, {0, 4, 7, 10}, {0, 4, 7, 11},
                                       {0, 3, 7, 10}, {0, 3, 6}, {0, 5, 7}, {0, 2, 7}};
const char* const kN[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
struct Case {
    const char* name;
    std::vector<Ch> p;
    int key;
    bool minor;
    double cents, noise;
};
const std::vector<Case> kCases = {
    {"pop en Sol", {{7, 0}, {4, 1}, {0, 0}, {2, 0}}, 7, false, 0, .02},
    {"menor desafinado -30 cents", {{9, 1}, {5, 0}, {0, 0}, {7, 0}}, -1, true, -30, .02},
    {"con septimas", {{2, 4}, {7, 2}, {0, 3}, {0, 3}}, 0, false, 0, .02},
    {"Mib con ruido y bateria", {{3, 0}, {8, 0}, {10, 0}, {0, 1}}, 3, false, 10, .08},
    {"sus y dim", {{2, 6}, {2, 0}, {11, 5}, {0, 0}}, -1, false, 0, .02}};

constexpr double kLen = 2.0; // segundos por acorde
constexpr int kReps = 4;

pipo::AudioBuffer progression(const Case& c, std::mt19937& rng) {
    std::normal_distribution<float> g;
    const double fs = 44100;
    const int n = static_cast<int>(c.p.size()) * kReps;
    pipo::AudioBuffer b(2, static_cast<std::size_t>(n * kLen * fs), fs);
    auto& l = b.channels[0];
    auto& r = b.channels[1];
    const auto frames = static_cast<long long>(b.frames());
    const auto note = [&](double t0, double midi, double amp, double dur) {
        const double f = 440 * std::pow(2, (midi - 69 + c.cents / 100) / 12);
        for (long long i = 0; i < static_cast<long long>(dur * fs); ++i) {
            const long long k = static_cast<long long>(t0 * fs) + i;
            if (k >= frames) break;
            const double t = static_cast<double>(i) / fs;
            double v = 0;
            for (int h = 1; h <= 10 && f * h < 12000; ++h)
                v += std::sin(2 * 3.14159265358979 * f * h * t) / std::pow(h, 1.2) * std::exp(-t * (1 + .5 * h));
            v *= amp * std::fmin(1.0, t * 200);
            l[static_cast<std::size_t>(k)] += static_cast<float>(v);
            r[static_cast<std::size_t>(k)] += static_cast<float>(v * .8);
        }
    };
    for (int i = 0; i < n; ++i) {
        const auto& ch = c.p[static_cast<std::size_t>(i) % c.p.size()];
        note(i * kLen, 36 + ch.root % 12, .25, kLen);
        for (int half = 0; half < 2; ++half)
            for (int x : kQ[static_cast<std::size_t>(ch.q)]) note(i * kLen + half * kLen / 2, 60 + (ch.root + x) % 12, .12, kLen / 2);
        for (int d = 0; d < 4; ++d)
            for (int k = 0; k < 4000; ++k) {
                const auto p = static_cast<long long>((i * kLen + d * .5) * fs) + k;
                if (p < frames) l[static_cast<std::size_t>(p)] += static_cast<float>(c.noise * 3 * g(rng) * std::exp(-k / 800.));
            }
    }
    for (std::size_t i = 0; i < b.frames(); ++i) {
        l[i] += static_cast<float>(c.noise * .2) * g(rng);
        r[i] += static_cast<float>(c.noise * .2) * g(rng);
    }
    return b;
}

double accuracy(const std::vector<pipo::Chord>& chords, const Case& c) {
    const int n = static_cast<int>(c.p.size()) * kReps;
    double ok = 0;
    for (const auto& o : chords)
        for (int j = 0; j < n; ++j) {
            const auto& ch = c.p[static_cast<std::size_t>(j) % c.p.size()];
            const double overlap = std::fmin(o.end, (j + 1) * kLen) - std::fmax(o.start, j * kLen);
            if (overlap > 0 && o.root == ch.root && o.quality == ch.q) ok += overlap;
        }
    return ok / (n * kLen);
}

void testHarmony() {
    std::mt19937 rng(7);
    std::vector<double> beats;
    for (double t = 0; t < 32; t += 0.5) beats.push_back(t);
    for (const auto& c : kCases) {
        const auto h = pipo::analyzeHarmony(progression(c, rng));
        const double free = accuracy(h.chords, c), snapped = accuracy(h.snapped(beats), c);
        std::printf("  %-28s acierto libre %.1f %%, a pulsos %.1f %%, tono %s%s (conf %.2f), afinacion %.0f\n", c.name,
                    free * 100, snapped * 100, kN[std::max(0, h.key)], h.minor ? "m" : "", h.keyConfidence, h.tuning);
        check(free > .85 && (c.key < 0 || (h.key == c.key && h.minor == c.minor)) && std::fabs(h.tuning - c.cents) < 6, c.name);
        bool onBeats = true;
        for (const auto& s : h.snapped(beats))
            onBeats = onBeats && std::fabs(s.start * 2 - std::round(s.start * 2)) < 1e-6;
        check(snapped >= free - 0.02 && onBeats, "a pulsos: cambios solo en pulsos y sin perder acierto");
    }
    const auto silent = pipo::analyzeHarmony(pipo::AudioBuffer(2, 48000, 48000));
    check(silent.chords.empty() || silent.chords[0].root < 0, "silencio");
    pipo::AudioBuffer tone(1, 48000 * 4, 48000);
    for (std::size_t i = 0; i < tone.frames(); ++i)
        tone.channels[0][i] = .4f * static_cast<float>(std::sin(static_cast<double>(i) * 2 * 3.14159265358979 * 440 / 48000));
    const auto one = pipo::analyzeHarmony(tone);
    check(!one.chords.empty() && one.chords[0].root < 0, "una sola nota no es acorde");
    check(pipo::relativeKey(9, true) == 0 && pipo::relativeKey(0, false) == 9, "relativas");
    // El remuestreo no deja pasar lo que esta por encima de la nueva mitad.
    std::vector<float> high(44100), low(44100);
    for (std::size_t i = 0; i < high.size(); ++i) {
        high[i] = static_cast<float>(std::sin(2 * 3.14159265358979 * 9000 * static_cast<double>(i) / 44100));
        low[i] = static_cast<float>(std::sin(2 * 3.14159265358979 * 1000 * static_cast<double>(i) / 44100));
    }
    const auto rms = [](const std::vector<float>& x) {
        double s = 0;
        for (std::size_t i = 100; i + 100 < x.size(); ++i) s += static_cast<double>(x[i]) * x[i];
        return std::sqrt(s / static_cast<double>(x.size() - 200));
    };
    const double rejected = rms(pipo::resample(high, 44100, 11025)), kept = rms(pipo::resample(low, 44100, 11025));
    check(rejected < 0.01 && std::abs(kept - 0.707) < 0.01, "remuestreo limitado en banda");
}

// --- Compas ---

pipo::Accents accents(const std::vector<double>& pattern, int beats, bool ternary = false) {
    pipo::Accents a;
    a.ternary = ternary;
    for (int i = 0; i < beats; ++i) a.strength.push_back(pattern[static_cast<std::size_t>(i) % pattern.size()]);
    return a;
}
std::vector<double> downbeats(int size, int beats) {
    std::vector<double> q;
    for (int i = 0; i < beats; ++i) q.push_back(i % size == 0 ? 0.95 : 0.03);
    return q;
}

void testMetre() {
    using M = pipo::Metre;
    auto e = pipo::estimateMetre(downbeats(4, 64), accents({3, 1, 2, 1}, 64));
    check(e.metre == M::fourFour && !e.ambiguous && e.beatsPerBar == 4 && e.quartersPerBeat == 1, "4/4");
    e = pipo::estimateMetre(downbeats(3, 63), accents({3, 1, 1}, 63));
    check(e.metre == M::threeFour && e.beatsPerBar == 3, "3/4");
    e = pipo::estimateMetre(downbeats(2, 64), accents({3, 1}, 64));
    check(e.metre == M::twoFour && !e.ambiguous && e.beatsPerBar == 2, "2/4 claro");
    e = pipo::estimateMetre(downbeats(2, 64), accents({3, 1, 2, 1}, 64));
    check(e.metre == M::twoFour && e.ambiguous && e.alternative == M::fourFour, "2/4 o 4/4: se dice que es dudoso");
    e = pipo::estimateMetre(downbeats(4, 64), accents({3, 1, 3, 1}, 64));
    check(e.metre == M::fourFour, "4/4 con acento igual en el 3");
    e = pipo::estimateMetre(downbeats(2, 64), accents({3, 2}, 64, true));
    check(e.metre == M::sixEight && e.beatsPerBar == 2 && e.quartersPerBeat == 1.5, "6/8 en dos (negra con puntillo)");
    e = pipo::estimateMetre(downbeats(6, 60), accents({3, 1, 1, 2, 1, 1}, 60));
    check(e.metre == M::sixEight && e.beatsPerBar == 6 && e.quartersPerBeat == 0.5 && !e.ambiguous, "6/8 en corcheas");
    e = pipo::estimateMetre(downbeats(6, 60), accents({3, 1, 2, 1, 2, 1}, 60));
    check(e.metre == M::threeFour && e.beatsPerBar == 6 && e.quartersPerBeat == 0.5, "3/4 en corcheas");
    // Parsimonia. 3/4 cuyos primeros tiempos a veces solo se marcan cada 6, con el primero de cada
    // dos compases mas fuerte: es 3/4, no un 6 con compases cortos.
    const auto marks = [](const std::vector<int>& lengths) {
        std::vector<double> q;
        for (int n : lengths)
            for (int i = 0; i < n; ++i) q.push_back(i == 0 ? 0.95 : 0.03);
        return q;
    };
    std::vector<int> mixed;
    for (int k = 0; k < 4; ++k)
        for (int n : {6, 6, 6, 3, 6, 6, 3}) mixed.push_back(n);
    const auto q = marks(mixed);
    e = pipo::estimateMetre(q, accents({3, 1.5, 1.6, 2.2, 1.5, 1.9}, static_cast<int>(q.size())));
    check(e.metre == M::threeFour && e.beatsPerBar == 3 && e.ambiguous && e.alternative == M::sixEight,
          "3/4 marcado a veces cada 6: 3/4, y se ensena el 6/8");
    // Un medio compas suelto es un compas raro, no otro compas.
    std::vector<int> one(16, 4);
    one[7] = 2;
    const auto q4 = marks(one);
    e = pipo::estimateMetre(q4, accents({3, 1, 2, 1}, static_cast<int>(q4.size())));
    check(e.metre == M::fourFour && e.beatsPerBar == 4, "un 2/4 suelto no cambia el 4/4");
    // Muchos medios compases: 2/4 solo si el tercer tiempo pesa casi como el primero.
    std::vector<int> halves;
    for (int k = 0; k < 6; ++k)
        for (int n : {4, 4, 4, 2, 2}) halves.push_back(n);
    const auto q2 = marks(halves);
    e = pipo::estimateMetre(q2, accents({3, 1, 2.9, 1}, static_cast<int>(q2.size())));
    check(e.metre == M::twoFour && e.alternative == M::fourFour, "2/4 marcado a veces cada 4: 2/4, y se ensena el 4/4");
    e = pipo::estimateMetre(q2, accents({3, 1, 2, 1}, static_cast<int>(q2.size())));
    check(e.metre == M::fourFour && e.ambiguous && e.alternative == M::twoFour,
          "con el 3 claramente mas flojo: 4/4, y se ensena el 2/4");
    // Sin ver los dos grupos de tres no se dice 6/8.
    e = pipo::estimateMetre(downbeats(6, 60), accents({3, 1, 1, 1, 1, 1}, 60));
    check(e.metre == M::threeFour && e.ambiguous && e.alternative == M::sixEight, "sin evidencia no hay 6/8");
    e = pipo::estimateMetre(downbeats(2, 64), accents({3, 2}, 64));
    check(e.metre != M::sixEight && e.alternative != M::sixEight, "dos tiempos binarios no son 6/8");
    e = pipo::estimateMetre({}, accents({3, 1, 1}, 63));
    check(e.metre == M::threeFour && e.confidence <= 0.5, "sin primeros tiempos: 3/4 con poca confianza");
    pipo::applyMetre(e, M::sixEight);
    check(e.metre == M::sixEight && e.quartersPerBeat > 0, "compas elegido a mano");
    // La subdivision se mide en el audio.
    const double sr = 44100;
    std::vector<double> beats;
    for (int i = 0; i < 24; ++i) beats.push_back(0.5 + i * 0.6);
    for (int parts : {2, 3}) {
        pipo::AudioBuffer audio(1, static_cast<std::size_t>(16 * sr), sr);
        for (double b : beats)
            for (int k = 0; k < parts; ++k) synth::addClick(audio, b + 0.6 * k / parts, k == 0 ? 0.8f : 0.4f);
        check(pipo::measureAccents(audio, beats).ternary == (parts == 3), "subdivision en " + std::to_string(parts));
    }
}

// --- Completar compases ---

// Detector perfecto: pulsos en su sitio y primer tiempo donde empieza cada compas.
pipo::Analysis perfect(const std::vector<double>& times, const std::vector<int>& position) {
    pipo::Analysis a;
    for (std::size_t i = 0; i < times.size(); ++i)
        a.tracking.beats.push_back({times[i], 1.0, 0.95, position[i] == 0 ? 0.95 : 0.03, 1});
    a.map = pipo::TempoMap::fromBeatTimes(times);
    a.lastBeat = static_cast<double>(times.size() - 1);
    return a;
}

struct Fixed {
    double worstMs = 0;
    int bars = 0;
    bool aligned = false;
};

// Aplica los empalmes a clicks en los primeros tiempos verdaderos y mide su distancia a la linea de compas.
Fixed complete(const std::vector<int>& lengths, bool cut, pipo::BarIssue::Kind expected) {
    std::vector<int> position;
    for (int length : lengths)
        for (int i = 0; i < length; ++i) position.push_back(i);
    std::vector<double> times;
    for (std::size_t i = 0; i < position.size(); ++i) times.push_back(static_cast<double>(i) * 0.5);
    const double duration = times.back() + 0.5, sr = 44100, fpb = 22050;
    const auto a = perfect(times, position);
    const auto report = pipo::findBarIssues(a, 4);
    check(report.issues.size() == 1 && report.issues[0].kind == expected &&
              report.issues[0].confidence >= pipo::kAutoBarConfidence,
          "se encuentra el compas raro con confianza alta");
    Fixed out;
    if (report.issues.empty()) return out;
    const auto& issue = report.issues[0];
    std::vector<double> ones;
    for (std::size_t i = 0; i < position.size(); ++i)
        if (position[i] == 0) ones.push_back(times[i]);
    const auto song = synth::clickTrack(ones, duration, sr, 2);
    auto stem = song;
    for (auto& c : stem.channels)
        for (auto& v : c) v *= 0.5f;
    const auto splice = pipo::planSplice(song, fpb, issue.start, issue.beats, 4, cut);
    const auto pieces = pipo::assemblePieces(static_cast<double>(song.frames()) / fpb, {splice});
    const auto x = pipo::renderPieces(song, fpb, pieces), y = pipo::renderPieces(stem, fpb, pieces);
    out.aligned = x.frames() == y.frames();
    for (std::size_t i = 0; out.aligned && i < x.frames(); ++i)
        out.aligned = std::abs(y.channels[0][i] - 0.5f * x.channels[0][i]) < 1e-6f;
    // Cada click debe caer en una linea de compas (multiplo de 2 s).
    for (std::size_t i = 0; i < x.frames(); ++i)
        if (std::abs(x.channels[0][i]) > 0.4f) {
            const double t = static_cast<double>(i) / sr, off = std::abs(t - std::round(t / 2.0) * 2.0);
            out.worstMs = std::max(out.worstMs, off * 1000);
            ++out.bars;
            i += static_cast<std::size_t>(0.1 * sr);
        }
    return out;
}

void testBars() {
    const auto with = [](int odd) {
        std::vector<int> l(8, 4);
        l.push_back(odd);
        l.insert(l.end(), 8, 4);
        return l;
    };
    using K = pipo::BarIssue::Kind;
    for (bool cut : {true, false}) {
        auto r = complete(with(2), cut, K::shortBar);
        std::printf("  2/4 intercalado, %s: peor %.2f ms en %d compases\n", cut ? "recortar" : "agrandar", r.worstMs, r.bars);
        check(r.worstMs < 1 && r.bars >= 16 && r.aligned, "compas de 2: todos en linea y pista alineada");
        r = complete(with(5), cut, K::longBar);
        std::printf("  compas de 5, %s: peor %.2f ms en %d compases\n", cut ? "recortar" : "agrandar", r.worstMs, r.bars);
        check(r.worstMs < 1 && r.bars >= 17 && r.aligned, "compas de 5: todos en linea y pista alineada");
    }
    check(pipo::preferCut(5, 4) && !pipo::preferCut(2, 4) && !pipo::preferCut(3, 4) && pipo::preferCut(1, 4) &&
              !pipo::preferCut(7, 4),
          "se elige el cambio menor");

    // Fallo del detector: falta un pulso, pero el compas dura lo que debe.
    std::vector<int> position;
    std::vector<double> times;
    for (int i = 0; i < 68; ++i)
        if (i != 34) times.push_back(i * 0.5), position.push_back(i % 4);
    const auto a = perfect(times, position);
    auto report = pipo::findBarIssues(a, 4);
    check(report.issues.size() == 1 && report.issues[0].kind == K::slip && report.issues[0].beats == 4 &&
              report.issues[0].confidence >= pipo::kAutoBarConfidence,
          "pulso perdido: es del detector, no del audio");
    std::vector<int> source;
    const auto fixed = pipo::renumberBars(a, report.issues, source);
    check(fixed.tracking.beats.size() == 68 && std::abs(fixed.map.timeAt(34) - 17.0) < 0.001 &&
              pipo::findBarIssues(fixed, 4).issues.empty() && source[33] == 33 && source[34] == -1 && source[35] == 34,
          "renumerado: el pulso vuelve a su sitio y no hay que cortar nada");
    // Los primeros tiempos posteriores caen en linea de compas sobre una referencia de clicks.
    std::vector<double> ones;
    for (int i = 0; i < 68; i += 4) ones.push_back(i * 0.5);
    const auto song = synth::clickTrack(ones, 34, 44100, 1);
    pipo::Conformer conformer;
    pipo::ConformOptions options;
    options.targetBpm = 120;
    const auto plan = pipo::Conformer::plan(fixed, song, options);
    const auto out = conformer.render(song, fixed, plan);
    double worst = 0;
    for (std::size_t i = 0; i < out.frames(); ++i)
        if (std::abs(out.channels[0][i]) > 0.4f) {
            const double t = static_cast<double>(i) / 44100;
            worst = std::max(worst, std::abs(t - std::round(t / 2) * 2) * 1000);
            i += 4410;
        }
    std::printf("  fallo del detector: peor %.2f ms\n", worst);
    check(worst < 1, "tras renumerar, primeros tiempos en linea de compas");

    check(pipo::findBarIssues(perfect({0, .5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5, 6}, {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0}), 4)
              .issues.empty(),
          "compases completos: nada que tocar");
    // Cuenta previa: un compas de silencio delante.
    const auto counted = pipo::renderPieces(song, 22050, {{-4, 4}, {0, 68}});
    check(counted.frames() == song.frames() + 88200 && counted.channels[0][88200] == song.channels[0][0] &&
              std::all_of(counted.channels[0].begin(), counted.channels[0].begin() + 87000, [](float v) { return v == 0; }),
          "un compas de cuenta delante");
}

} // namespace

int main(int argc, char** argv) {
    const std::string name = argc > 1 ? argv[1] : "";
    if (name == "harmony") testHarmony();
    else if (name == "metre") testMetre();
    else if (name == "bars_complete") testBars();
    else return 2;
    return failures ? 1 : 0;
}
