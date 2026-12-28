// Medida sobre canciones reales, sin intervencion: procesa como la aplicacion, vuelve a pasar la red
// por el resultado y cuenta cuantos primeros tiempos caen en linea de compas, por regiones.
// Uso: pipo_app_songs <trabajo> <cancion> <bpm>            (medida)
//      pipo_app_songs <trabajo> <cancion> lyrics <modelo>  (letra oida y letra que queda)
#include <cstdio>

#include <juce_cryptography/juce_cryptography.h>

#include "Controller.h"
#include "Export.h"
#include "PluginEditor.h"
#include "Files.h"
#include "Transcriber.h"
#include "pipo/WavIO.h"

using namespace pipoapp;

namespace {

void report(const Snapshot& s, pipo::ActivationModel& network, const juce::String& label) {
    const auto& r = *s.result;
    // Para comparar entre versiones: sin correcciones, el audio tiene que salir identico.
    for (const auto& file : r.files) std::printf("sha256 %s %s\n", juce::SHA256(file).toHexString().toRawUTF8(), label.toRawUTF8());
    const auto peaks = pipo::pickPeaks(network.run(*r.audio, {}));
    std::vector<double> downs;
    for (double t : peaks.downbeats)
        if (downs.empty() || t - downs.back() > 0.3) downs.push_back(t);
    const std::pair<double, double> regions[] = {{0, 60}, {60, 120}, {120, 180}, {180, 200}, {200, 207}, {207, 1e9}};
    std::printf("%s: dur %.1f s, %d compases oidos\n", label.toRawUTF8(), r.audio->duration(), static_cast<int>(downs.size()));
    if (std::getenv("PIPO_DETALLE"))
        for (double t : peaks.beats) {
            const double source = r.mapping.toSource(t);
            if (source > 199 && source < 209) std::printf("    b origen %.2f salida %.3f pulso %.2f\n", source, t, r.grid.beat(t));
        }
    for (const auto& [from, to] : regions) {
        int total = 0, on = 0;
        std::vector<double> offsets;
        for (double t : downs) {
            const double source = r.mapping.toSource(t);
            if (source < from || source >= to) continue;
            const double beat = r.grid.beat(t);
            const auto bar = r.grid.barAt(beat);
            double off = beat - bar.start;
            if (off > bar.beats / 2.0) off -= bar.beats;
            if (std::getenv("PIPO_DETALLE") && source > 196 && source < 214)
                std::printf("    d origen %.2f salida %.3f desfase %+.2f\n", source, t, off);
            ++total;
            on += std::abs(off) < 0.12;
            offsets.push_back(off);
        }
        if (!total) continue;
        std::sort(offsets.begin(), offsets.end());
        std::printf("  origen %3.0f-%3.0f s: en el 1: %2d de %2d, desfase mediano %+.2f pulsos\n", from, std::min(to, 999.0), on, total,
                    offsets[offsets.size() / 2]);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const juce::ScopedJuceInitialiser_GUI gui;
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const auto work = cwd.getChildFile(juce::String::fromUTF8(argv[1]));
    const auto song = cwd.getChildFile(juce::String::fromUTF8(argv[2]));
    work.createDirectory();
#ifndef PIPO_TEST_MODEL
    std::printf("sin modelo de IA\n");
    return 77;
#else
    if (juce::String(argv[3]) == "lyrics") {
        const auto audio = pipo::readWav(toPath(song));
        auto transcriber = makeWhisperTranscriber(cwd.getChildFile(juce::String::fromUTF8(argv[4])));
        if (!transcriber) return 77;
        auto heard = transcriber->run(audio, {});
        std::printf("--- oido\n");
        for (const auto& segment : heard) {
            if (segment.words.empty()) continue;
            std::printf("%7.2f %7.2f ns=%.2f |", segment.words.front().start, segment.words.back().end, segment.noSpeech);
            for (const auto& w : segment.words) std::printf(" %s(%.2f)", w.text.toRawUTF8(), w.confidence);
            std::printf("\n");
        }
        std::vector<HeardSegment> repeated;
        const auto cleaned = linesFrom(cleanSegments(heard, audio.mono(), audio.sampleRate, &repeated));
        std::printf("--- queda\n");
        for (const auto& line : cleaned.lines) std::printf("%7.2f %7.2f | %s\n", line.start, line.end, line.text().toRawUTF8());
        std::printf("--- quitado, recuperable\n");
        for (const auto& line : hiddenLines(repeated)) std::printf("%7.2f %7.2f | %s\n", line.start, line.end, line.text().toRawUTF8());
        return 0;
    }
    Controller c({juce::File(PIPO_TEST_MODEL), work.getChildFile("datos")});
    c.loadSong(song);
    c.waitForIdle(300000);
    c.setTargetBpm(juce::String(argv[3]).getDoubleValue());
    c.waitForIdle(300000);
    c.process();
    c.waitForIdle(300000);
    auto s = c.snapshot();
    if (!s.result) {
        std::printf("error: %s\n", s.error.toRawUTF8());
        return 1;
    }
    for (const auto& e : s.bars)
        std::printf("compas raro en %.2f s: tipo %d, %d pulsos (contados %d), propuesta %d\n", e.issue.time,
                    static_cast<int>(e.issue.kind), e.issue.beats, e.issue.counted, e.recommended);
    for (const auto& r : s.recounts)
        std::printf("recuento %d: %.2f-%.2f s, contados %d, quedan %d\n", static_cast<int>(r.kind), r.from, r.to, r.counted, r.beats);
    for (const auto& [from, to] : s.unsure) std::printf("dudoso sin resolver %.2f-%.2f s\n", from, to);
    const auto sections = [](const Snapshot& now) {
        for (const auto& e : now.sections)
            std::printf("tramo %s %.2f-%.2f s (compases %lld-%lld%s): natural %.2f, alrededor %.2f, conservado %d, estirado %.1f %%, modo %d\n",
                        e.metre ? "de compas" : "de tempo", e.from, e.to, e.fromBar, e.toBar - 1, e.toEnd ? ", hasta el final" : "",
                        e.natural, e.base, e.metre ? e.beats : e.bpm, e.stretch * 100, e.mode);
        if (now.sections.empty()) std::printf("sin tramos\n");
    };
    sections(s);
    if (std::getenv("PIPO_DETALLE") && s.beats) {
        const auto& a = s.beats->analysis;
        const auto& times = a.map.beatTimes();
        for (std::size_t i = 0; i < times.size(); ++i)
            if (times[i] > 196 && times[i] < 214) {
                double raw = -1, ev = 0;
                if (i < a.tracking.beats.size()) raw = a.tracking.beats[i].time, ev = a.tracking.beats[i].evidence;
                std::printf("    pulso %zu: mapa %.3f red %.3f ev %.2f salida %.0f\n", i, times[i], raw, ev,
                            static_cast<double>(i) - s.grid.firstBeat + s.grid.leadBeats);
            }
        for (const auto& d : a.tracking.downbeats)
            if (d.time > 196 && d.time < 214) std::printf("    primer %.2f p=%.2f\n", d.time, d.probability);
    }
    auto network = pipo::makeBeatThisModel(toPath(juce::File(PIPO_TEST_MODEL)));
    const auto name = song.getFileNameWithoutExtension();
    report(s, *network, name + " (enderezado)");
    if (!s.sections.empty()) {
        c.setAllSections(1);
        c.waitForIdle(300000);
        s = c.snapshot();
        if (!s.result) return 1;
        sections(s);
        std::printf("mapa: %s (deriva MIDI %.3f ms en 10 min)\n", tempoSummary(tempoMarks(s)).toRawUTF8(), midiDriftMs(tempoMarks(s)));
        report(s, *network, name + " (conservado)");
    }
    return 0;
#endif
}
