#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "pipo/Bars.h"
#include "pipo/Conformer.h"
#include "pipo/NeuralTracker.h"
#include "pipo/PathText.h"
#include "pipo/SignalsmithStretcher.h"
#include "pipo/WavIO.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace {

int usage() {
    std::fputs(
        "Uso:\n"
        "  pipotempo analyze in.wav [opciones] [--json]\n"
        "  pipotempo conform in.wav out.wav --bpm BPM [opciones] [--tightness 0..1]\n"
        "                    [--downbeat-offset N] [--click clic.wav] [--float]\n"
        "Opciones:\n"
        "  --engine auto|ai|dsp     motor de deteccion (auto: IA si hay modelo)\n"
        "  --model RUTA             modelo ONNX (por defecto, beat_this.onnx junto al programa)\n"
        "  --hint BPM               BPM aproximado\n"
        "  --beats-per-bar auto|N   beats por compas\n",
        stderr);
    return 2;
}

// Carpeta del ejecutable.
fs::path programDirectory() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
    return fs::path(buffer).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    std::error_code ec;
    return fs::weakly_canonical(fs::path(buffer.c_str()), ec).parent_path();
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

std::unique_ptr<pipo::Conformer> makeConformer(const std::string& engine, const std::optional<fs::path>& model) {
    const fs::path path = model.value_or(programDirectory() / "beat_this.onnx");
    bool ai = engine == "ai";
    if (engine == "auto") {
        std::error_code ec;
        ai = pipo::builtWithOnnx() && fs::is_regular_file(path, ec);
        if (!ai)
            std::fprintf(stderr, "Aviso: %s; se usa el motor clasico (menos fiable con canciones reales).\n",
                         pipo::builtWithOnnx() ? "no se encuentra el modelo de IA" : "version compilada sin IA");
    }
    if (!ai) return std::make_unique<pipo::Conformer>();
    return std::make_unique<pipo::Conformer>(std::make_unique<pipo::AiBeatTracker>(pipo::makeBeatThisModel(path)),
                                             std::make_unique<pipo::SignalsmithStretcher>());
}

std::string clock(double seconds) {
    char text[32];
    const int s = static_cast<int>(std::floor(seconds));
    std::snprintf(text, sizeof text, "%d:%02d", s / 60, s % 60);
    return text;
}

void printWarnings(const pipo::Analysis& a, std::FILE* to) {
    if (a.doubtful.empty()) return;
    std::fprintf(to, "Aviso: tramos dudosos del original; conviene revisarlos de oido (--click):\n");
    for (const auto& r : a.doubtful)
        std::fprintf(to, "  %s - %s  %s (confianza %.0f %%)\n", clock(r.from).c_str(), clock(r.to).c_str(),
                     r.reason.c_str(), 100 * r.confidence);
}

void printRegions(const char* name, const std::vector<pipo::Region>& regions) {
    std::printf("  \"%s\": [", name);
    for (std::size_t i = 0; i < regions.size(); ++i)
        std::printf("%s\n    {\"from\": %.3f, \"to\": %.3f, \"confidence\": %.3f, \"reason\": \"%s\"}", i ? "," : "",
                    regions[i].from, regions[i].to, regions[i].confidence, regions[i].reason.c_str());
    std::printf("\n  ],\n");
}

// Salida mas un metronomo en la rejilla, acentuando el primer tiempo.
pipo::AudioBuffer withClick(const pipo::AudioBuffer& audio, double bpm, int beatsPerBar) {
    auto mix = audio;
    for (auto& c : mix.channels)
        for (auto& v : c) v *= 0.6f;
    const double sr = audio.sampleRate;
    for (std::int64_t k = 0;; ++k) {
        const auto start = static_cast<std::size_t>(std::llround(static_cast<double>(k) * 60.0 / bpm * sr));
        if (start >= mix.frames()) break;
        const bool accent = k % beatsPerBar == 0;
        const double frequency = accent ? 2400 : 1600, level = accent ? 0.5 : 0.28;
        for (std::size_t i = 0; i < static_cast<std::size_t>(0.03 * sr) && start + i < mix.frames(); ++i) {
            const double t = static_cast<double>(i) / sr;
            const auto v = static_cast<float>(level * std::sin(2 * 3.14159265358979323846 * frequency * t) * std::exp(-t / 0.006));
            for (auto& c : mix.channels) c[start + i] += v;
        }
    }
    float peak = 0;
    for (const auto& c : mix.channels)
        for (float v : c) peak = std::max(peak, std::abs(v));
    if (peak > 0.99f)
        for (auto& c : mix.channels)
            for (auto& v : c) v *= 0.99f / peak;
    return mix;
}

double parseNumber(const std::string& s, const std::string& option) {
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || *end != '\0') throw pipo::Error("Valor no numerico para " + option + ": " + s);
    return v;
}

int run(const std::vector<fs::path>& args) {
    if (args.empty()) return usage();
    const std::string command = pipo::pathText(args[0]);
    std::vector<fs::path> files;
    pipo::ConformOptions options;
    bool json = false, floatOutput = false;
    std::string engine = "auto";
    std::optional<fs::path> model, click;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string a = pipo::pathText(args[i]);
        const auto value = [&]() {
            if (++i >= args.size()) throw pipo::Error("Falta el valor de " + a);
            return parseNumber(pipo::pathText(args[i]), a);
        };
        if (a == "--hint") options.hintBpm = value();
        else if (a == "--bpm") options.targetBpm = value();
        else if (a == "--tightness") {
            options.tightness = value();
            if (!(options.tightness >= 0 && options.tightness <= 1)) throw pipo::Error("--tightness debe estar entre 0 y 1");
        } else if (a == "--engine") {
            if (++i >= args.size()) throw pipo::Error("Falta el valor de " + a);
            engine = pipo::pathText(args[i]);
            if (engine != "auto" && engine != "ai" && engine != "dsp") throw pipo::Error("--engine debe ser auto, ai o dsp");
        } else if (a == "--model" || a == "--click") {
            if (++i >= args.size()) throw pipo::Error("Falta el valor de " + a);
            (a == "--model" ? model : click) = args[i];
        } else if (a == "--downbeat-offset") {
            const double v = value();
            if (!(std::abs(v) <= 64 && v == std::floor(v))) throw pipo::Error("--downbeat-offset debe ser un entero");
            options.downbeatOffset = static_cast<int>(v);
        } else if (a == "--beats-per-bar") {
            if (i + 1 < args.size() && pipo::pathText(args[i + 1]) == "auto") {
                ++i;
                options.beatsPerBar = pipo::kAutoBeatsPerBar;
                continue;
            }
            const double v = value();
            if (!(v >= 1 && v <= 32 && v == static_cast<int>(v))) throw pipo::Error("--beats-per-bar debe ser un entero de 1 a 32");
            options.beatsPerBar = static_cast<int>(v);
        } else if (a == "--json") json = true;
        else if (a == "--float") floatOutput = true;
        else if (a.rfind("--", 0) == 0) throw pipo::Error("Opcion desconocida: " + a);
        else files.push_back(args[i]);
    }

    if (command == "analyze" && files.size() == 1) {
        const auto conformer = makeConformer(engine, model);
        const auto audio = pipo::readWav(files[0]);
        pipo::TrackOptions track;
        track.hintBpm = options.hintBpm;
        auto a = conformer->analyze(audio, track, options.tightness);
        if (options.beatsPerBar != pipo::kAutoBeatsPerBar) { // compas fijado a mano
            if (options.beatsPerBar < 1 || options.beatsPerBar > 32) throw pipo::Error("beats-per-bar debe estar entre 1 y 32");
            std::vector<double> q;
            for (const auto& b : a.tracking.beats)
                if (b.downbeat >= 0) q.push_back(b.downbeat);
            a.beatsPerBar = options.beatsPerBar;
            if (!q.empty()) {
                const auto bars = pipo::estimateBars(q, options.beatsPerBar);
                a.barPhase = bars.phase;
                a.barConfidence = bars.confidence;
            }
        }
        if (json) {
            std::printf("{\n  \"duration\": %.6f,\n  \"sampleRate\": %.0f,\n  \"channels\": %d,\n", audio.duration(),
                        audio.sampleRate, audio.numChannels());
            std::printf("  \"engine\": \"%s\",\n  \"beatsPerBar\": %d,\n  \"barConfidence\": %.3f,\n  \"barPhase\": %d,\n",
                        a.tracking.engine.c_str(), a.beatsPerBar, a.barConfidence, a.barPhase);
            std::printf("  \"snapBiasMs\": %.2f,\n", a.tracking.snapBiasMs);
            printRegions("sections", a.sections);
            printRegions("doubtful", a.doubtful);
            std::printf("  \"bpm\": %.4f,\n  \"minBpm\": %.4f,\n  \"maxBpm\": %.4f,\n  \"beats\": [", a.medianBpm, a.minBpm, a.maxBpm);
            const auto& times = a.map.beatTimes();
            for (std::size_t i = 0; i < times.size(); ++i)
                std::printf("%s\n    {\"time\": %.5f, \"detected\": %.5f, \"weight\": %.3f, \"evidence\": %.3f, \"downbeat\": %.3f, \"agree\": %d}",
                            i ? "," : "", times[i], a.tracking.beats[i].time, a.tracking.beats[i].weight,
                            a.tracking.beats[i].evidence, a.tracking.beats[i].downbeat, a.tracking.beats[i].agree);
            std::printf("\n  ]\n}\n");
        } else {
            std::printf("Duracion: %.2f s, %.0f Hz, %d canal(es)\n", audio.duration(), audio.sampleRate, audio.numChannels());
            std::printf("BPM: %.3f (entre %.3f y %.3f)\n", a.medianBpm, a.minBpm, a.maxBpm);
            std::printf("Beats: %zu, primero con onset en %.3f s\n", a.map.beatTimes().size(), a.map.timeAt(a.firstBeat));
            std::printf("Motor: %s. Compas: %d beats (confianza %.0f %%)\n", a.tracking.engine.c_str(), a.beatsPerBar,
                        100 * a.barConfidence);
            printWarnings(a, stdout);
        }
        return 0;
    }
    if (command == "conform" && files.size() == 2) {
        if (options.targetBpm == 0) throw pipo::Error("Falta --bpm");
        std::error_code ec;
        if (fs::equivalent(files[0], files[1], ec)) throw pipo::Error("La salida no puede ser el archivo de entrada");
        if (click && fs::weakly_canonical(*click, ec) == fs::weakly_canonical(files[0], ec))
            throw pipo::Error("--click no puede ser el archivo de entrada");
        const auto conformer = makeConformer(engine, model);
        const auto audio = pipo::readWav(files[0]);
        const auto r = conformer->conform(audio, options);
        if (click)
            pipo::writeWav(*click, withClick(r.audio, options.targetBpm, r.plan.beatsPerBar), pipo::WavFormat::Pcm24);
        const auto clipped = pipo::writeWav(files[1], r.audio, floatOutput ? pipo::WavFormat::Float32 : pipo::WavFormat::Pcm24);
        std::printf("Origen: %.3f BPM (entre %.3f y %.3f)\n", r.analysis.medianBpm, r.analysis.minBpm, r.analysis.maxBpm);
        std::printf("Salida: %.3f BPM, %.2f s, primer beat en el compas %d\n", options.targetBpm, r.audio.duration(),
                    static_cast<int>(r.plan.leadBeats) / r.plan.beatsPerBar + 1);
        std::printf("Motor: %s. Compas: %d beats%s\n", r.analysis.tracking.engine.c_str(), r.plan.beatsPerBar,
                    options.beatsPerBar == pipo::kAutoBeatsPerBar ? " (estimado)" : "");
        printWarnings(r.analysis, stdout);
        if (r.verification) {
            const auto& v = *r.verification;
            std::printf("Verificacion (%d beats): error medio %.2f ms, mediano %.2f ms, maximo %.2f ms, deriva %+.4f BPM\n",
                        v.beats, v.meanErrorMs, v.medianErrorMs, v.maxErrorMs, v.driftBpm);
        }
        if (clipped) std::printf("Aviso: %zu muestras recortadas (usa --float para evitarlo)\n", clipped);
        return 0;
    }
    return usage();
}

int guarded(const std::vector<fs::path>& args) {
    try {
        return run(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8); // los mensajes y las rutas van en UTF-8
    return guarded({argv + 1, argv + argc});
}
#else
int main(int argc, char** argv) { return guarded({argv + 1, argv + argc}); }
#endif
