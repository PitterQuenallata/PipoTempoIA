// Pruebas del controlador y del procesador. Uso: pipo_app_tests <caso> <carpeta de trabajo>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>

#include "Controller.h"
#include "Export.h"
#include "Files.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Synth.h"
#include "Text.h"
#include "pipo/SignalsmithStretcher.h"
#include "pipo/WavIO.h"

// Cuenta las reservas de memoria del hilo actual mientras esta activado.
namespace {
thread_local bool countAllocations = false;
thread_local int allocations = 0;
}
void* operator new(std::size_t size) {
    if (countAllocations) ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace pipoapp;

namespace {

int failures = 0;
juce::File work;

void check(bool ok, const juce::String& what) {
    std::printf("  [%s] %s\n", ok ? "ok" : "FALLO", what.toRawUTF8());
    if (!ok) ++failures;
}

juce::File modelFile() {
#ifdef PIPO_TEST_MODEL
    return juce::File(PIPO_TEST_MODEL);
#else
    return work.getChildFile("sin_modelo.onnx");
#endif
}
constexpr bool hasModel() {
#ifdef PIPO_TEST_MODEL
    return true;
#else
    return false;
#endif
}

Controller::Config config() { return {modelFile(), work.getChildFile("datos")}; }

pipo::AudioBuffer music(double duration = 40, double sr = 44100, std::uint32_t seed = 3) {
    return synth::band(synth::beatTimes({}, 0.4, duration), duration, sr, 4, seed);
}

juce::File writeSong(const juce::String& name, const pipo::AudioBuffer& audio) {
    const auto file = work.getChildFile(name);
    pipo::writeWav(toPath(file), audio, pipo::WavFormat::Pcm24);
    return file;
}

bool wait(Controller& c, const char* what = "trabajo") {
    const bool idle = c.waitForIdle(50000);
    if (!idle) check(false, juce::String("no termina: ") + what);
    return idle;
}

void loadAndWait(Controller& c, const juce::File& file) {
    c.loadSong(file);
    wait(c, "carga");
    const auto s = c.snapshot();
    if (!s.analysis) std::printf("  error: %s\n", s.error.toRawUTF8());
}

Snapshot processAndWait(Controller& c, double bpm) {
    c.setTargetBpm(bpm);
    wait(c);
    c.process();
    wait(c, "procesado");
    auto s = c.snapshot();
    if (!s.result) std::printf("  error: %s\n", s.error.toRawUTF8());
    return s;
}

bool sameAudio(const pipo::AudioBuffer& a, const pipo::AudioBuffer& b) {
    return a.sampleRate == b.sampleRate && a.channels == b.channels;
}

void testLoad() {
    const auto song = writeSong("cancion.wav", music());
    Controller c(config());
    check(!c.snapshot().song && c.snapshot().busy == JobKind::none, "empieza vacio");
    loadAndWait(c, song);
    const auto s = c.snapshot();
    check(s.song != nullptr && s.analysis != nullptr && s.error.isEmpty(), "carga y analiza");
    if (!s.analysis) return;
    const auto& a = s.analysis->analysis;
    check(std::abs(a.medianBpm - 111) < 1.0, "tempo detectado " + juce::String(a.medianBpm, 3));
    check(a.tracking.engine == (hasModel() ? "ai" : "dsp"), "motor " + juce::String(a.tracking.engine));
    check(s.grid.beatsPerBar == 4, "compas de 4");
    check(c.progress() >= 0 && c.progress() <= 1, "progreso en 0..1");
    c.loadSong(work.getChildFile("no_existe.wav"));
    wait(c);
    check(c.snapshot().error.contains("No se encuentra"), "archivo inexistente: " + c.snapshot().error);
    const auto text = work.getChildFile("texto.wav");
    text.replaceWithText("esto no es audio");
    c.loadSong(text);
    wait(c);
    check(c.snapshot().error.contains("No se puede leer") && !c.snapshot().song, "archivo que no es audio");
    loadAndWait(c, writeSong("silencio.wav", pipo::AudioBuffer(2, 44100 * 10, 44100)));
    check(c.snapshot().error == tx("El archivo está en silencio."), "silencio: " + c.snapshot().error);
}

void testRetarget() {
    const auto song = writeSong("cancion.wav", music());
    Controller c(config());
    loadAndWait(c, song);
    const int runs = c.networkRuns();
    check(runs == (hasModel() ? 1 : 0), "la red se ha ejecutado una vez");
    std::size_t previous = 0;
    for (double bpm : {111.0, 112.5, 222.0, 111.0, 55.5}) {
        const auto s = processAndWait(c, bpm);
        check(s.result && s.result->plan.targetBpm == bpm, "procesa a " + bpmText(bpm));
        if (!s.result) return;
        const double ratio = s.analysis->analysis.medianBpm / bpm;
        check(ratio > 0.7 && ratio < 1.42, "nivel del pulso " + juce::String(s.analysis->analysis.medianBpm, 2));
        const double seconds = s.result->audio->duration();
        check(seconds > 36 && seconds < 46, "duracion razonable a " + bpmText(bpm) + ": " + juce::String(seconds, 2) + " s");
        previous = s.result->audio->frames();
    }
    check(previous > 0 && c.networkRuns() == runs, "cambiar de BPM no repite la red");

    c.setBeatsPerBar(3);
    check(c.snapshot().grid.beatsPerBar == 3 && !c.snapshot().result, "compas de 3 invalida el resultado");
    c.shiftDownbeat(1);
    check(c.snapshot().settings.downbeatOffset == 1, "tiempo 1 +1");
    c.shiftDownbeat(1);
    check(c.snapshot().settings.downbeatOffset == -1, "tiempo 1 da la vuelta");
    c.shiftDownbeat(1);
    check(c.snapshot().settings.downbeatOffset == 0, "y vuelve a 0");
    check(!c.setTargetBpm(10) && !c.setTargetBpm(500), "BPM fuera de rango rechazado");
    check(c.networkRuns() == runs, "sin repetir la red");
}

void testExport() {
    const auto audio = music();
    const auto song = writeSong(tx("Mi canción.wav"), audio);
    Controller c(config());
    loadAndWait(c, song);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result->files.size() == 1 && s.result->files[0].getFileName() == tx("Mi canción - 111 BPM.wav"),
          "nombre por defecto: " + s.result->files[0].getFileName());
    check(s.result->files[0].isAChildOf(c.rendersFolder()), "archivo de arrastre en la carpeta de datos");

    // Igual que el nucleo llamado directamente (como la CLI).
    const auto source = pipo::readWav(toPath(song));
    auto conformer = hasModel()
                         ? std::make_unique<pipo::Conformer>(
                               std::make_unique<pipo::AiBeatTracker>(pipo::makeBeatThisModel(toPath(modelFile()))),
                               std::make_unique<pipo::SignalsmithStretcher>())
                         : std::make_unique<pipo::Conformer>();
    pipo::ConformOptions options;
    options.targetBpm = 111;
    options.verify = false;
    const auto direct = conformer->conform(source, options);
    bool close = direct.audio.frames() == s.result->audio->frames();
    double worst = 0;
    for (int ch = 0; close && ch < 2; ++ch)
        for (std::size_t i = 0; i < direct.audio.frames(); ++i)
            worst = std::max(worst, static_cast<double>(std::abs(direct.audio.channels[static_cast<std::size_t>(ch)][i] -
                                                                 s.result->audio->channels[static_cast<std::size_t>(ch)][i])));
    check(close && worst < 1e-3, "mismo audio que el nucleo (diferencia maxima " + juce::String(worst, 7) + ")");
    check(s.result->verification && s.result->verification->medianErrorMs < 10,
          "comprobacion: mediana " +
              juce::String(s.result->verification ? s.result->verification->medianErrorMs : -1.0, 2) + " ms");

    const auto first = s.result->files[0];
    const auto destination = work.getChildFile("salida.wav");
    c.exportTo(destination);
    wait(c);
    check(destination.existsAsFile() && destination.hasIdenticalContentTo(first), "exporta una copia identica");
    juce::WavAudioFormat wav;
    const auto info = [&](const juce::File& f) {
        return std::unique_ptr<juce::AudioFormatReader>(wav.createReaderFor(f.createInputStream().release(), true));
    };
    auto reader = info(destination);
    check(reader && reader->bitsPerSample == 24 && !reader->usesFloatingPointData && reader->sampleRate == 44100,
          "WAV de 24 bits a 44.1 kHz");
    const auto size = song.getSize();
    c.exportTo(song);
    wait(c);
    check(c.snapshot().error.isNotEmpty() && song.getSize() == size, "no sobrescribe el original: " + c.snapshot().error);

    c.markDragged(); // como si ya estuviera en una pista del DAW
    c.setFloat32(true);
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->files[0] != first && first.existsAsFile(), "32 bits: archivo nuevo, el arrastrado sigue");
    const auto second = s.result ? s.result->files[0] : juce::File();
    c.setFloat32(false);
    wait(c);
    check(!second.existsAsFile(), "lo que nunca se arrastro se borra");
    c.setFloat32(true);
    wait(c);
    s = c.snapshot();
    if (s.result) {
        reader = info(s.result->files[0]);
        check(reader && reader->bitsPerSample == 32 && reader->usesFloatingPointData, "WAV de 32 bits float");
    }
}

void testFormats() {
    const auto audio = music(20, 48000);
    juce::AudioBuffer<float> buffer(2, static_cast<int>(audio.frames()));
    for (int c = 0; c < 2; ++c) buffer.copyFrom(c, 0, audio.channels[static_cast<std::size_t>(c)].data(), buffer.getNumSamples());
    juce::AiffAudioFormat aiff;
    juce::FlacAudioFormat flac;
    juce::WavAudioFormat wav;
    for (juce::AudioFormat* format : std::initializer_list<juce::AudioFormat*>{&wav, &aiff, &flac}) {
        const auto file = work.getChildFile("cancion" + format->getFileExtensions()[0]);
        {
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto writer = format->createWriterFor(
                stream, juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
            check(writer != nullptr && writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()),
                  "escribe " + file.getFileName());
        }
        Controller c(config());
        loadAndWait(c, file);
        const auto s = c.snapshot();
        check(s.analysis && s.song->audio->frames() == audio.frames() && s.song->audio->sampleRate == 48000 &&
                  std::abs(s.analysis->analysis.medianBpm - 111) < 1,
              "lee y analiza " + file.getFileName());
    }
    // MP3: solo si se indica un archivo (JUCE no escribe MP3).
    if (const auto path = juce::SystemStats::getEnvironmentVariable("PIPO_TEST_MP3", {}); path.isNotEmpty()) {
        Controller c(config());
        loadAndWait(c, juce::File(path));
        const auto s = c.snapshot();
        std::printf("  MP3: cargado %d, %.2f s, error: %s\n", s.song != nullptr,
                    s.song ? s.song->audio->duration() : 0.0, s.error.toRawUTF8());
        check(s.song != nullptr, "lee MP3");
    }
}

void testState() {
    const auto song = writeSong("cancion.wav", music());
    const auto stem = writeSong("bajo.wav", music());
    juce::String state;
    {
        Controller c(config());
        loadAndWait(c, song);
        c.addStems({stem});
        wait(c);
        c.setTargetBpm(112.25);
        c.setBeatsPerBar(2);
        c.shiftDownbeat(1);
        c.setFloat32(true);
        c.player().setVolume(0.5f);
        c.player().setMetronome(true);
        state = c.saveState();
    }
    check(state.length() < 2000, "el estado no guarda audio (" + juce::String(state.length()) + " bytes)");
    {
        Controller c(config());
        c.restoreState(state);
        wait(c);
        const auto s = c.snapshot();
        check(s.analysis && s.songFile == song && s.settings.targetBpm == 112.25 && s.settings.beatsPerBar == 2 &&
                  s.settings.downbeatOffset == 1 && s.settings.float32 && s.stems.size() == 1 && s.stems[0] == stem,
              "recupera cancion, pistas y ajustes");
        check(c.player().volume() == 0.5f && c.player().metronome(), "recupera volumen y metronomo");
        check(c.saveState() == state, "ida y vuelta identica");
    }
    song.deleteFile();
    Controller c(config());
    c.restoreState(state);
    wait(c);
    const auto s = c.snapshot();
    check(!s.song && s.error.contains("No se encuentra") && s.error.contains("cancion.wav"), "falta el archivo: " + s.error);
    check(c.saveState().contains("cancion.wav") && s.settings.targetBpm == 112.25, "conserva la ruta y los ajustes");
    c.restoreState("basura <<<");
    c.restoreState({});
    check(c.snapshot().songFile == song, "un estado roto no cambia nada");
}

// Espera a que el progreso llegue a `at` (o termine).
void reach(Controller& c, double at) {
    while (c.snapshot().busy != JobKind::none && c.progress() < at) juce::Thread::sleep(1);
}

void testCancel() {
    const auto song = writeSong("cancion.wav", music(60));
    Controller c(config());
    for (double at : {0.0, 0.05, 0.2, 0.6, 0.85}) {
        c.loadSong(song);
        reach(c, at);
        const bool wasBusy = c.snapshot().busy != JobKind::none;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        c.cancel();
        wait(c, "cancelar");
        const double ms = juce::Time::getMillisecondCounterHiRes() - start;
        const auto s = c.snapshot();
        check(s.busy == JobKind::none && s.error.isEmpty() && (!wasBusy || !s.analysis),
              "cancela el analisis al " + juce::String(at) + " en " + juce::String(ms, 0) + " ms");
    }
    c.analyse();
    wait(c);
    check(c.snapshot().analysis != nullptr, "despues se puede volver a analizar");
    for (double at : {0.0, 0.4, 0.8}) {
        c.setTargetBpm(112);
        c.process();
        reach(c, at);
        const bool wasBusy = c.snapshot().busy != JobKind::none;
        c.cancel();
        wait(c, "cancelar");
        check(!wasBusy || !c.snapshot().result || at > 0.7, "cancela el procesado al " + juce::String(at));
        c.setTargetBpm(111);
    }
    // Cambiar un ajuste o la cancion a mitad de trabajo.
    c.process();
    c.setTargetBpm(113);
    wait(c);
    check(!c.snapshot().result && c.snapshot().error.isEmpty(), "cambiar el BPM cancela el procesado");
    c.process();
    c.loadSong(song);
    wait(c);
    check(!c.snapshot().result && c.snapshot().analysis, "cargar otra cancion cancela el procesado");
    const auto folders = c.rendersFolder().findChildFiles(juce::File::findDirectories, false);
    bool empty = false;
    for (const auto& f : folders) empty = empty || f.getNumberOfChildFiles(juce::File::findFiles) == 0;
    check(!empty, "no quedan carpetas a medias");
}

void testDestroy() {
    const auto song = writeSong("cancion.wav", music(60));
    for (int ms : {0, 20, 100, 300, 800}) {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        {
            Controller c(config());
            c.loadSong(song);
            juce::Thread::sleep(ms);
        }
        check(juce::Time::getMillisecondCounterHiRes() - start < ms + 8000, "destruir analizando tras " + juce::String(ms) + " ms");
    }
    for (int ms : {0, 30, 150}) {
        auto p = std::make_unique<PluginProcessor>(config());
        loadAndWait(p->controller(), song);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
        p->controller().setTargetBpm(112);
        p->controller().process();
        juce::Thread::sleep(ms);
        editor.reset();
        p.reset();
        check(true, "destruir editor y procesador procesando tras " + juce::String(ms) + " ms");
    }
}

void testStems() {
    const auto mix = music(40);
    const auto song = writeSong("cancion.wav", mix);
    auto quiet = pipo::readWav(toPath(song)); // tal como quedo en disco (la mezcla puede recortar)
    for (auto& ch : quiet.channels)
        for (auto& v : ch) v *= 0.5f;
    // Copia identica: el estirador no es exactamente lineal en amplitud, asi que solo una entrada
    // igual permite comparar muestra a muestra que la pista lleva el mismo mapa.
    const auto good = work.getChildFile("voz.wav");
    song.copyFileTo(good);
    auto longer = mix;
    for (auto& ch : longer.channels) ch.resize(ch.size() + 44100, 0.0f);
    const auto tooLong = writeSong("larga.wav", longer);
    auto shifted = quiet;
    const std::size_t delay = static_cast<std::size_t>(0.37 * 44100);
    for (auto& ch : shifted.channels) {
        ch.insert(ch.begin(), delay, 0.0f);
        ch.resize(mix.frames());
    }
    const auto late = writeSong("tarde.wav", shifted);
    const auto rate = writeSong("48k.wav", music(40, 48000));

    Controller c(config());
    loadAndWait(c, song);
    for (const auto& [file, expected] : {std::pair{tooLong, "no dura lo mismo"}, std::pair{late, "no empieza en el mismo punto"},
                                         std::pair{rate, "otra frecuencia"}}) {
        c.addStems({file});
        wait(c);
        const auto s = c.snapshot();
        check(s.stems.isEmpty() && s.error.contains(expected), s.error);
    }
    c.addStems({good, song});
    wait(c);
    check(c.snapshot().stems.size() == 1 && c.snapshot().error.isEmpty(), "acepta la pista buena y no la propia cancion");
    const auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result->files.size() == 2 && s.result->files[1].getFileName() == "voz - 111 BPM.wav", "genera cancion y pista");
    const auto a = pipo::readWav(toPath(s.result->files[0])), b = pipo::readWav(toPath(s.result->files[1]));
    double worst = 0;
    for (std::size_t i = 0; i < a.frames() && a.frames() == b.frames(); ++i)
        worst = std::max(worst, static_cast<double>(std::abs(a.channels[0][i] - b.channels[0][i])));
    check(a.frames() == b.frames() && worst < 1e-6, "mismo mapa en la pista (diferencia " + juce::String(worst, 5) + ")");
    const auto folder = work.getChildFile("exportado");
    folder.createDirectory();
    c.exportTo(folder);
    wait(c);
    c.exportTo(folder);
    wait(c);
    check(folder.getNumberOfChildFiles(juce::File::findFiles) == 4, "exportar dos veces no sobrescribe");
    c.clearStems();
    check(c.snapshot().stems.isEmpty() && !c.snapshot().result, "quitar pistas invalida el resultado");
}

void testMissingModel() {
    const auto song = writeSong("cancion.wav", music());
    for (bool broken : {false, true}) {
        auto conf = config();
        conf.model = work.getChildFile(broken ? "roto.onnx" : "no_existe.onnx");
        if (broken) conf.model.replaceWithText("no es un modelo");
        Controller c(conf);
        loadAndWait(c, song);
        const auto s = c.snapshot();
        check(s.analysis && s.analysis->classic && s.analysis->analysis.tracking.engine == "dsp",
              broken ? "modelo roto: usa el metodo clasico" : "sin modelo: usa el metodo clasico");
        check(s.notice.contains(tx("clásico")) && s.error.isEmpty(), "aviso visible: " + s.notice);
        check(processAndWait(c, 111).result != nullptr, "y procesa");
    }
}

void testPreview() {
    const auto song = writeSong("cancion.wav", music());
    PluginProcessor p(config());
    p.prepareToPlay(44100, 512);
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> buffer(2, 512), original(2, 512);
    const auto fill = [&] {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i) buffer.setSample(c, i, std::sin(0.01f * static_cast<float>(i + c)) * 1.3f);
    };
    const auto untouched = [&] {
        fill();
        original.makeCopyOf(buffer);
        p.processBlock(buffer, midi);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i)
                if (buffer.getSample(c, i) != original.getSample(c, i)) return false;
        return true;
    };
    check(untouched(), "sin cancion: el audio pasa intacto");
    auto& c = p.controller();
    loadAndWait(c, song);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    const auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    check(untouched(), "sin reproducir: el audio pasa intacto");

    auto& player = c.player();
    player.setVolume(1.0f);
    player.setUseResult(false);
    player.seek(10.0);
    player.setPlaying(true);
    p.processBlock(buffer, midi); // aplica el salto
    const auto& source = *s.song->audio;
    check(std::abs(player.position() - (10.0 + 512 / 44100.0)) < 1e-6, "posicion tras un bloque");
    fill();
    countAllocations = true;
    p.processBlock(buffer, midi);
    countAllocations = false;
    double worst = 0;
    const auto offset = static_cast<std::size_t>(10 * 44100 + 512);
    for (int i = 0; i < 512; ++i)
        worst = std::max(worst, static_cast<double>(std::abs(buffer.getSample(0, i) - source.channels[0][offset + static_cast<std::size_t>(i)])));
    check(worst < 1e-3, "reproduce el original (diferencia " + juce::String(worst, 6) + ")");

    // A/B en la posicion musical equivalente.
    const auto& map = s.analysis->analysis.map;
    const auto& plan = s.result->plan;
    const double before = player.position();
    player.setUseResult(true);
    countAllocations = true;
    p.processBlock(buffer, midi);
    countAllocations = false;
    const double resultTime = (map.beatAt(before) - plan.firstBeat + plan.leadBeats) * 60.0 / plan.targetBpm;
    const double expected = map.timeAt((resultTime + 512 / 44100.0) * plan.targetBpm / 60.0 - plan.leadBeats + plan.firstBeat);
    check(std::abs(player.position() - expected) < 1e-4, "A/B conserva el punto musical");
    worst = 0;
    const double at = resultTime * 44100;
    for (int i = 0; i < 500; ++i) {
        const auto k = static_cast<std::size_t>(at) + static_cast<std::size_t>(i);
        const float x = s.result->audio->channels[0][k], y = s.result->audio->channels[0][k + 1];
        const auto f = static_cast<float>(at - std::floor(at));
        worst = std::max(worst, static_cast<double>(std::abs(buffer.getSample(0, i) - (x + f * (y - x)))));
    }
    check(worst < 0.05, "suena el resultado (diferencia " + juce::String(worst, 4) + ")");
    player.setUseResult(false);
    p.processBlock(buffer, midi);
    check(std::abs(player.position() - (before + 2 * 512 / 44100.0)) < 0.02, "y vuelve al original en el mismo sitio");

    // Metronomo: acentos en el primer tiempo del resultado.
    player.setUseResult(true);
    player.setVolume(1.0f);
    const auto peakAt = [&](bool click, double time) {
        player.setMetronome(click);
        player.seek(map.timeAt(time * plan.targetBpm / 60.0 - plan.leadBeats + plan.firstBeat));
        player.setPlaying(true);
        p.processBlock(buffer, midi);
        juce::AudioBuffer<float> copy;
        copy.makeCopyOf(buffer);
        return copy;
    };
    const double bar = 4 * 4 * 60.0 / 111;
    const auto with = peakAt(true, bar), without = peakAt(false, bar);
    double added = 0;
    for (int i = 0; i < 512; ++i)
        added = std::max(added, static_cast<double>(std::abs(with.getSample(0, i) - 0.7f * without.getSample(0, i))));
    check(added > 0.2, "el metronomo suena en la linea de compas (" + juce::String(added, 3) + ")");

    // Otras frecuencias, mono y final del audio.
    p.prepareToPlay(96000, 64);
    juce::AudioBuffer<float> mono(1, 64);
    player.seek(5.0);
    countAllocations = true;
    p.processBlock(mono, midi);
    countAllocations = false;
    player.seek(1e6);
    p.processBlock(mono, midi);
    check(!player.isPlaying(), "se para al llegar al final");
    check(allocations == 0, "el hilo de audio no reserva memoria (" + juce::String(allocations) + ")");
}

// El hilo de audio sigue mientras cambian los datos.
void testSwap() {
    const auto song = writeSong("cancion.wav", music(20));
    PluginProcessor p(config());
    p.prepareToPlay(48000, 128);
    std::atomic<bool> stop{false}, bad{false};
    std::thread audio([&] {
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        int n = 0;
        while (!stop) {
            p.controller().player().setPlaying(true);
            if (++n % 50 == 0) p.controller().player().setUseResult(n % 100 == 0);
            buffer.clear();
            p.processBlock(buffer, midi);
            if (!(buffer.getMagnitude(0, 128) <= 1.0f)) bad = true;
        }
    });
    auto& c = p.controller();
    for (int round = 0; round < 3; ++round) {
        loadAndWait(c, song);
        check(processAndWait(c, 111 + round).result != nullptr, "procesa mientras suena " + juce::String(round));
        for (int k = 0; k < 20; ++k) c.shiftDownbeat(1);
    }
    stop = true;
    audio.join();
    check(!bad, "salida siempre valida");
}

void testInstances() {
    const auto song = writeSong("cancion.wav", music());
    PluginProcessor a(config()), b(config()), c(config());
    a.controller().loadSong(song);
    b.controller().loadSong(song);
    c.controller().loadSong(song);
    wait(a.controller());
    wait(b.controller());
    wait(c.controller());
    for (auto* p : {&a, &b, &c}) {
        p->controller().setTargetBpm(111);
        p->controller().process();
    }
    wait(a.controller());
    wait(b.controller());
    wait(c.controller());
    const auto ra = a.controller().snapshot().result, rb = b.controller().snapshot().result,
               rc = c.controller().snapshot().result;
    check(ra && rb && rc, "tres instancias a la vez");
    if (!(ra && rb && rc))
        for (auto* p : {&a, &b, &c}) {
            const auto s = p->controller().snapshot();
            std::printf("    resultado %d, analisis %d, error: %s\n", s.result != nullptr, s.analysis != nullptr, s.error.toRawUTF8());
        }
    if (ra && rb && rc) {
        check(sameAudio(*ra->audio, *rb->audio) && sameAudio(*ra->audio, *rc->audio), "mismo resultado");
        check(ra->files[0] != rb->files[0] && rb->files[0] != rc->files[0] && ra->files[0] != rc->files[0],
              "cada una escribe su propio archivo");
    }
}

#include "edit_tests.inc"
#include "feature_tests.inc"

// Procesa sin esperar a la letra, que puede seguir en marcha.
Snapshot processAndWaitTempo(Controller& c, double bpm) {
    c.setTargetBpm(bpm);
    c.process();
    for (int i = 0; i < 6000; ++i) {
        const auto s = c.snapshot();
        if (s.busy == JobKind::none && s.result) return s;
        juce::Thread::sleep(5);
    }
    return c.snapshot();
}

#include "lyrics_tests.inc"
#include "tempo_tests.inc"
#include "simplify_tests.inc"
#include "arrange_tests.inc"

// Cancion de 5 minutos: el dibujo completo debe ser rapido y el del cursor, casi gratis.
void testPerf() {
    const auto song = writeSong("larga.wav", synth::clickTrack(synth::beatTimes({}, 0.5, 300), 300, 44100, 2));
    PluginProcessor p({work.getChildFile("sin_modelo.onnx"), work.getChildFile("datos")});
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->setSize(1440, 900);
    loadAndWait(p.controller(), song);
    editor->refresh();
    const auto time = [&](int times, const std::function<void(int)>& paint) {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < times; ++i) paint(i);
        return (juce::Time::getMillisecondCounterHiRes() - start) / times;
    };
    auto& wave = editor->waveform();
    juce::Image image(juce::Image::ARGB, wave.getWidth() * 2, wave.getHeight() * 2, true); // pantalla retina
    const auto draw = [&] {
        juce::Graphics g(image);
        g.addTransform(juce::AffineTransform::scale(2.0f));
        wave.paintEntireComponent(g, false);
    };
    for (double length : {300.0, 30.0, 3.0}) {
        const double ms = time(10, [&](int i) {
            editor->showRange(100 + i * length * 0.05, length); // cada vez cambia: se redibuja entero
            draw();
        });
        check(ms < 120, "redibujar " + juce::String(length) + " s visibles: " + juce::String(ms, 1) + " ms");
    }
    editor->showRange(0, 300);
    draw();
    const double cursor = time(100, [&](int i) {
        wave.setPlayhead(i * 2.0);
        draw();
    });
    check(cursor < 20, "mover el cursor (onda en cache): " + juce::String(cursor, 2) + " ms");
}

void testEditor() {
    const auto song = writeSong("cancion.wav", music());
    PluginProcessor p(config());
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    check(editor->getWidth() == 1200 && editor->getHeight() == 760, "1200 x 760 (limitado a la pantalla)");
    check(!editor->isInterestedInFileDrag({"/x/y.txt"}) && editor->isInterestedInFileDrag({song.getFullPathName()}),
          "acepta solo audio");
    editor->filesDropped({song.getFullPathName()}, 100, 100);
    wait(p.controller());
    editor->refresh();
    check(p.controller().snapshot().analysis != nullptr, "soltar un archivo lo carga");
    const auto s = processAndWait(p.controller(), 111);
    editor->refresh();
    if (!s.result) return check(false, "no hay resultado");
    // El propio resultado arrastrado fuera no debe volver a cargarse.
    check(!editor->isInterestedInFileDrag({s.result->files[0].getFullPathName()}), "ignora sus propios resultados");
    int unnamed = 0, controls = 0;
    for (auto* child : editor->getChildren()) {
        const bool control = dynamic_cast<juce::Button*>(child) || dynamic_cast<juce::Slider*>(child) ||
                             dynamic_cast<juce::ComboBox*>(child) || dynamic_cast<juce::TextEditor*>(child) ||
                             dynamic_cast<juce::ScrollBar*>(child) || dynamic_cast<WaveformView*>(child) ||
                             dynamic_cast<DragTile*>(child);
        if (!control) continue;
        ++controls;
        if (child->getTitle().isEmpty()) ++unnamed;
    }
    check(controls > 20 && unnamed == 0, juce::String(controls) + " controles, sin nombre: " + juce::String(unnamed));
    // Teclado: marcador, mover 1 ms, borrar y deshacer.
    editor->setViewResult(false);
    auto& wave = editor->waveform();
    auto& c = p.controller();
    wave.selectMarker(8);
    const auto count = timesOf(c).size();
    const double at = timesOf(c)[8];
    wave.keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
    editor->refresh();
    check(std::abs(timesOf(c)[8] - at - 0.001) < 1e-9 && wave.selectedMarker() == 8, "flecha: mueve el marcador 1 ms");
    wave.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
    editor->refresh();
    check(timesOf(c).size() == count - 1, "Suprimir borra el marcador");
    const juce::KeyPress undoKey('z', juce::ModifierKeys::commandModifier, 0);
    const juce::KeyPress redoKey('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0);
    editor->keyPressed(undoKey);
    check(timesOf(c).size() == count, "Cmd+Z deshace");
    editor->keyPressed(redoKey);
    check(timesOf(c).size() == count - 1, "Mayus+Cmd+Z rehace");
    editor->keyPressed(undoKey);
    editor->keyPressed(undoKey);
    check(c.snapshot().beatEdits.empty(), "sin correcciones");

    // Texto legible: al menos 4.5:1.
    const auto luminance = [](juce::Colour k) {
        const auto f = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * f(k.getFloatRed()) + 0.7152 * f(k.getFloatGreen()) + 0.0722 * f(k.getFloatBlue());
    };
    const auto ratio = [&](juce::Colour a, juce::Colour b) {
        const double x = luminance(a) + 0.05, y = luminance(b) + 0.05;
        return x > y ? x / y : y / x;
    };
    for (bool dark : {true, false}) {
        editor->setTheme(dark ? ThemeChoice::dark : ThemeChoice::light);
        check(colour::dark == dark, dark ? "tema oscuro" : "tema claro");
        // Peor fondo: un boton activado sobre el panel mas su brillo.
        const auto glass = colour::panel.overlaidWith(juce::Colours::white.withAlpha(dark ? 0.07f : 0.7f));
        const auto pressed = glass.overlaidWith(colour::ink.withAlpha(dark ? 0.26f : 0.16f));
        double worst = 100;
        for (auto [text, back] :
             {std::pair{colour::text, glass}, std::pair{colour::dim, glass}, std::pair{colour::error, colour::background},
              std::pair{colour::accentText, colour::background}, std::pair{colour::onGold, colour::gold},
              std::pair{colour::onGold, colour::goldPressed}, std::pair{colour::dim, colour::content},
              std::pair{colour::dim, colour::background}, std::pair{colour::text, colour::content},
              std::pair{colour::onGold, colour::doubt}, std::pair{colour::text, pressed}})
            worst = std::min(worst, ratio(text, back));
        check(worst >= 4.5, "contraste minimo del texto " + juce::String(worst, 2) + ":1");
        // Los fondos son grises neutros, sin tinte calido.
        bool neutral = true;
        for (auto k : {colour::background, colour::content, colour::panel, colour::line, colour::wave, colour::text, colour::dim})
            neutral = neutral && std::abs(static_cast<int>(k.getRed()) - static_cast<int>(k.getBlue())) <= 8 &&
                      k.getRed() <= k.getBlue();
        check(neutral, "fondos, onda y texto neutros");
    }
    // La preferencia es de la persona: otra instancia la lee y no va en el estado del proyecto.
    editor->setTheme(ThemeChoice::light);
    {
        PluginProcessor other(config());
        std::unique_ptr<PluginEditor> second(static_cast<PluginEditor*>(other.createEditor()));
        check(!colour::dark, "otra instancia abre con el tema elegido");
    }
    check(!c.saveState().containsIgnoreCase("tema"), "el tema no se guarda en el proyecto");
    editor->setTheme(ThemeChoice::system);
    check(colour::dark == juce::Desktop::getInstance().isDarkModeActive(), "Sistema sigue al sistema");

    for (auto size : {std::pair{940, 610}, std::pair{1600, 1000}}) {
        editor->setSize(size.first, size.second);
        bool inside = true;
        for (auto* child : editor->getChildren())
            if (child->isVisible() && !child->getBounds().isEmpty() && dynamic_cast<juce::TooltipWindow*>(child) == nullptr)
                inside = inside && editor->getLocalBounds().contains(child->getBounds());
        check(inside, "todo dentro a " + juce::String(size.first) + "x" + juce::String(size.second));
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string name = argv[1];
    const juce::ScopedJuceInitialiser_GUI gui;
    work = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[2]));
    work.deleteRecursively();
    for (int i = 0; i < 20 && !work.createDirectory(); ++i) juce::Thread::sleep(10); // casos en paralelo
    try {
        if (name == "load") testLoad();
        else if (name == "retarget") testRetarget();
        else if (name == "export") testExport();
        else if (name == "formats") testFormats();
        else if (name == "state") testState();
        else if (name == "cancel") testCancel();
        else if (name == "destroy") testDestroy();
        else if (name == "stems") testStems();
        else if (name == "missing_model") testMissingModel();
        else if (name == "preview") testPreview();
        else if (name == "swap") testSwap();
        else if (name == "instances") testInstances();
        else if (name == "editor") testEditor();
        else if (name == "perf") testPerf();
        else if (name == "anchor") testAnchor();
        else if (name == "markers") testMarkers();
        else if (name == "clips") testClips();
        else if (name == "undo") testUndo();
        else if (name == "old_state") testOldState();
        else if (name == "bars") testBarsApp();
        else if (name == "bar_manual") testBarManual();
        else if (name == "count_in") testCountIn();
        else if (name == "harmony") testHarmonyApp();
        else if (name == "folders") testFolders();
        else if (name == "lyr_clean") testLyrClean();
        else if (name == "lyr_align") testLyrAlign();
        else if (name == "lyr_edit") testLyrEdit();
        else if (name == "lyr_state") testLyrState();
        else if (name == "lyr_map") testLyrMap();
        else if (name == "lyr_export") testLyrExport();
        else if (name == "lyr_download") testLyrDownload();
        else if (name == "lyr_jobs") testLyrJobs();
        else if (name == "lyr_real") return testLyrReal();
        else if (name == "tempo_rit") testTempoRit();
        else if (name == "tempo_change") testTempoChange();
        else if (name == "tempo_accel") testTempoAccel();
        else if (name == "tempo_metre") testTempoMetre();
        else if (name == "tempo_slip") testTempoSlip();
        else if (name == "tempo_doubt") testTempoDoubt();
        else if (name == "tempo_drift") testTempoDrift();
        else if (name == "tempo_map") testTempoMap();
        else if (name == "tempo_count") testTempoCount();
        else if (name == "tempo_network") testTempoNetwork();
        else if (name == "grid_combo") testGridCombo();
        else if (name == "bar_drag") testBarDrag();
        else if (name == "bar_shift") testBarShift();
        else if (name == "bar_count") testBarCount();
        else if (name == "bar_tap") testBarTap();
        else if (name == "bar_ui") testBarUi();
        else if (name == "respect") testRespect();
        else if (name == "listen") testListenReview();
        else if (name == "layout") testLayout();
        else if (name == "pull") testPull();
        else if (name == "pull_metres") testPullMetres();
        else if (name == "dynamics") testDynamics();
        else if (name == "numbering") testNumbering();
        else if (name == "arrange_ui") testArrangeUi();
        else return 2;
    } catch (const std::exception& e) {
        std::printf("  [FALLO] excepcion: %s\n", e.what());
        return 1;
    }
    return failures ? 1 : 0;
}
