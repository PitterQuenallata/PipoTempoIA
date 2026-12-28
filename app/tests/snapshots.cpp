// Dibuja el editor fuera de pantalla en varios estados y tamanos y guarda los PNG.
// Uso: pipo_app_snapshots <carpeta> [arreglo|sencillo|tempo|letra]
#include <array>
#include <cstdio>
#include <thread>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Synth.h"
#include "Text.h"
#include "pipo/Metre.h"
#include "pipo/WavIO.h"

using namespace pipoapp;

namespace {

struct FixedTempo : juce::AudioPlayHead {
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo info;
        info.setBpm(120.0);
        return info;
    }
};

juce::File folder;

void save(PluginEditor& editor, const juce::String& name, bool result = false, const std::function<void()>& prepare = {}) {
    for (bool dark : {true, false}) {
        editor.setTheme(dark ? ThemeChoice::dark : ThemeChoice::light);
        for (auto [width, height] : {std::pair{1000, 640}, std::pair{1200, 760}, std::pair{1440, 900}}) {
            editor.setSize(width, height);
            if (result) editor.setViewResult(true);
            editor.refresh();
            if (prepare) prepare();
            const auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
            const auto file = folder.getChildFile(name + (dark ? "-oscuro-" : "-claro-") + juce::String(width) + "x" +
                                                  juce::String(height) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream(file);
            juce::PNGImageFormat().writeImageToStream(image, stream);
            std::printf("%s\n", file.getFullPathName().toRawUTF8());
        }
    }
}

// Letra inventada para las capturas (nunca la de una cancion de verdad).
class SnapshotTranscriber : public Transcriber {
public:
    explicit SnapshotTranscriber(std::atomic<bool>& block) : block_(block) {}
    std::vector<HeardSegment> run(const pipo::AudioBuffer&, const pipo::Job& job) override {
        job.report(0.42);
        while (block_) {
            job.check();
            juce::Thread::sleep(5);
        }
        const char* lines[] = {"Camino por la mañana cantando,", "la luz se asoma en la ventana", "y el río lleva su canción",
                               "hasta la orilla del mar.", "Canta, corazón, sin miedo,", "que el día ya comenzó",
                               "y cada paso que doy", "me acerca un poco más.", "Suena la campana a lo lejos,",
                               "los pájaros vuelven al árbol"};
        std::vector<HeardSegment> out;
        double at = 4.3;
        int n = 0;
        for (const auto* line : lines) {
            HeardSegment segment;
            for (const auto& w : juce::StringArray::fromTokens(tx(line), " ", "")) {
                segment.words.push_back({w, at, at + 0.5, ++n % 9 == 0 ? 0.3f : 0.92f});
                at += 0.6;
            }
            out.push_back(segment);
            at += 1.4;
        }
        return out;
    }

private:
    std::atomic<bool>& block_;
};

// Sirve parte del "modelo" y se queda parado: para retratar una descarga en marcha.
struct HalfServer {
    juce::StreamingSocket listener;
    std::atomic<bool> quit{false};
    std::thread thread;
    HalfServer() {
        listener.createListener(0, "127.0.0.1");
        thread = std::thread([this] {
            std::unique_ptr<juce::StreamingSocket> client(listener.waitForNextConnection());
            if (!client) return;
            char request[2048];
            client->read(request, sizeof(request), false);
            const juce::String head("HTTP/1.1 200 OK\r\nContent-Length: 574000000\r\nConnection: close\r\n\r\n");
            client->write(head.toRawUTF8(), head.length());
            juce::HeapBlock<char> chunk(1 << 16, true);
            for (long long sent = 0; sent < 230000000 && !quit;) { // el socket aceptado no bloquea al escribir
                if (client->waitUntilReady(false, 100) != 1) continue;
                const int n = client->write(chunk.getData(), 1 << 16);
                if (n > 0) sent += n;
            }
            while (!quit) juce::Thread::sleep(20);
        });
    }
    ~HalfServer() {
        quit = true;
        listener.close();
        thread.join();
    }
};

void lyricStates(const juce::File& work, const juce::File& song, const juce::File& model) {
    HalfServer server;
    std::atomic<bool> block{false};
    Controller::Config config{model, work.getChildFile("letra")};
    config.lyricsModel = {"http://127.0.0.1:" + juce::String(server.listener.getBoundPort()) + "/m.bin", "modelo.bin", "0",
                          574000000};
    config.transcriber = [&block](const juce::File&) { return std::make_unique<SnapshotTranscriber>(block); };
    PluginProcessor p(config);
    auto& c = p.controller();
    Preferences preferences(config.dataFolder);
    preferences.set("panelAbierto", 1);
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
    c.loadSong(song);
    c.waitForIdle(60000);
    editor->refresh();
    editor->panel().show(PanelTab::lyrics);
    save(*editor, "20-letra-sin-ia", false, [&] { editor->showRange(0, 40); });
    c.downloadLyricsModel();
    for (int i = 0; i < 1000 && c.lyricsProgress() < 0.39; ++i) juce::Thread::sleep(5);
    save(*editor, "21-letra-descargando", false, [&] { editor->panel().tick(); });
    c.cancelLyrics();
    c.waitForIdle(60000);
    save(*editor, "22-letra-continuar", false, [&] { editor->showRange(0, 40); });
    // Modelo de mentira "instalado".
    const auto fake = config.dataFolder.getChildFile("models").getChildFile("modelo.bin");
    fake.deleteFile();
    {
        juce::FileOutputStream out(fake);
        out.setPosition(574000000 - 1);
        out.writeByte(0);
    }
    config.dataFolder.getChildFile("models").getChildFile("modelo.bin.part").deleteFile();
    save(*editor, "23-letra-lista-para-sacar", false, [&] { editor->showRange(0, 40); });
    block = true;
    c.transcribe();
    for (int i = 0; i < 1000 && c.lyricsProgress() < 0.4; ++i) juce::Thread::sleep(5);
    save(*editor, "24-letra-sacando", false, [&] { editor->panel().tick(); });
    block = false;
    c.waitForIdle(60000);
    c.player().seek(12.0);
    editor->refresh();
    save(*editor, "25-letra", false, [&] {
        editor->showRange(0, 30);
        editor->panel().lyrics().selectLine(1);
        editor->panel().lyrics().setTime(12.0);
    });
    save(*editor, "25b-letra-toda-la-cancion", false, [&] { editor->showRange(0, 1000); });
    save(*editor, "26-letra-editando", false, [&] {
        editor->showRange(0, 30);
        editor->panel().lyrics().selectLine(2);
        editor->panel().lyrics().startEdit();
    });
    editor->panel().lyrics().finishEdit(false);
    save(*editor, "27-pegar", false, [&] {
        editor->pasteSheet().open();
        editor->pasteSheet().setText(tx("Camino por la mañana cantando\nla luz se asoma en la ventana\n\n[Coro]\nCanta, corazón"));
    });
    editor->pasteSheet().setVisible(false);
    c.pasteLyrics(tx("Camino por la mañana cantando,\nla luz se asoma en la ventana\nesta línea no la canta nadie\n"
                     "Canta, corazón, sin miedo,\nque el día ya comenzó"));
    editor->refresh();
    save(*editor, "28-pegada-sin-hora", false, [&] {
        editor->showRange(0, 30);
        editor->panel().lyrics().selectLine(2);
    });
    c.undo();
    c.process();
    c.waitForIdle(60000);
    c.player().seek(12.0);
    editor->refresh();
    save(*editor, "29-letra-resultado", true, [&] {
        editor->showRange(0, 30);
        editor->panel().lyrics().setTime(11.8);
    });
    editor->panel().show(PanelTab::chords);
    save(*editor, "30-acordes-con-letra", true, [&] { editor->showRange(0, 30); });
    preferences.set("panelAbierto", 0);
    save(*editor, "31-panel-cerrado-con-letra", true, [&] { editor->showRange(0, 30); });
    preferences.set("panelAbierto", 1);
    preferences.set("vista", 0);
}

// Pulsos exactos para retratar los tramos.
struct KnownTracker : pipo::BeatTracker {
    std::vector<double> beats;
    std::vector<int> position;
    pipo::BeatTrackResult track(const pipo::AudioBuffer&, const pipo::TrackOptions&, const pipo::Job&) override {
        pipo::BeatTrackResult r;
        r.engine = "ai";
        r.bpm = 120;
        for (std::size_t i = 0; i < beats.size(); ++i) {
            pipo::Beat b;
            b.time = beats[i];
            b.weight = b.evidence = 1;
            b.downbeat = position[i] == 0 ? 0.95 : 0.02;
            r.beats.push_back(b);
            if (position[i] == 0) r.downbeats.push_back({beats[i], 0.95});
        }
        return r;
    }
};

// La letra, y detras lo mismo repetido muchas veces en un instante: se quita y se puede recuperar.
class RepeatingTranscriber : public Transcriber {
public:
    std::vector<HeardSegment> run(const pipo::AudioBuffer&, const pipo::Job&) override {
        std::vector<HeardSegment> out;
        const auto line = [&](const char* text, double at, double step) {
            HeardSegment segment;
            for (const auto& w : juce::StringArray::fromTokens(tx(text), " ", ""))
                segment.words.push_back({w, at, at + step * 0.8, 0.9f}), at += step;
            out.push_back(segment);
        };
        line("Camino por la mañana cantando,", 4.0, 0.6);
        line("la luz se asoma en la ventana", 8.0, 0.6);
        for (int i = 0; i < 12; ++i) line("y el río lleva su canción", 14.0 + 0.05 * i, 0.001);
        return out;
    }
};

void tempoStates(const juce::File& work, const juce::File& model) {
    KnownTracker known;
    double at = 0.6;
    const auto add = [&](int bars, double bpm, int size) {
        for (int bar = 0; bar < bars; ++bar)
            for (int i = 0; i < size; ++i) known.beats.push_back(at), known.position.push_back(i), at += 60.0 / bpm;
    };
    add(12, 120, 4);
    add(1, 110, 4);
    add(2, 101, 4);
    add(10, 120, 4);
    add(1, 120, 2);
    add(10, 120, 4);
    const auto song = work.getChildFile(tx("Canción con frenazo.wav"));
    pipo::writeWav(toPath(song), synth::bars(known.beats, known.position, at + 1, 44100, 11), pipo::WavFormat::Pcm24);
    Controller::Config config{model, work.getChildFile("tempo")};
    config.tracker = [known] { return std::make_unique<KnownTracker>(known); };
    config.lyricsModel = {"http://127.0.0.1:9/m.bin", "modelo.bin", "0", 16};
    config.transcriber = [](const juce::File&) { return std::make_unique<RepeatingTranscriber>(); };
    config.dataFolder.getChildFile("models").createDirectory();
    config.dataFolder.getChildFile("models").getChildFile("modelo.bin").replaceWithText("0123456789012345");
    PluginProcessor p(config);
    auto& c = p.controller();
    Preferences preferences(config.dataFolder);
    preferences.set("panelAbierto", 1);
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
    save(*editor, "40-tempo-vacio", false, [&] { editor->panel().show(PanelTab::review); });
    c.loadSong(song);
    c.waitForIdle(60000);
    c.setTargetBpm(125);
    c.waitForIdle(60000);
    editor->refresh();
    editor->panel().show(PanelTab::review);
    save(*editor, "41-tempo-tramos", false, [&] { editor->showRange(0, 80); });
    c.process();
    c.waitForIdle(60000);
    editor->refresh();
    save(*editor, "42-tempo-enderezado", true, [&] { editor->showRange(0, 80); });
    c.setAllSections(1);
    c.waitForIdle(60000);
    editor->refresh();
    save(*editor, "43-tempo-conservado", true, [&] { editor->showRange(10, 40); });
    for (const auto& section : c.snapshot().sections)
        if (!section.metre) c.setSectionMode(section.id, 2);
    c.waitForIdle(60000);
    editor->refresh();
    save(*editor, "44-tempo-pasos", true, [&] { editor->showRange(0, 80); });
    for (const auto& section : c.snapshot().sections)
    editor->panel().show(PanelTab::review);
    save(*editor, "46-compases-entrada", true, [&] { editor->showRange(0, 40); });
    c.setMetre(static_cast<int>(pipo::Metre::sixEight));
    c.waitForIdle(60000);
    editor->refresh();
    save(*editor, "47-rejilla-6-8", false, [&] { editor->showRange(0, 30); });
    c.setMetre(0);
    c.waitForIdle(60000);
    c.transcribe();
    c.waitForIdle(60000);
    editor->refresh();
    editor->panel().show(PanelTab::lyrics);
    save(*editor, "48-letra-quitadas", false, [&] { editor->showRange(0, 40); });
    preferences.set("vista", 0);
}

// Los estados de la version sencilla: guia, "Revisar" con ninguna, una y varias cosas, burbuja,
// arrastre de un compas, marcar a mano y Escuchar.
void simpleStates(const juce::File& work, const juce::File& model) {
    const auto make = [&](const char* name, const std::vector<std::array<double, 3>>& parts) {
        KnownTracker known;
        double at = 0.6;
        for (const auto& [bars, bpm, size] : parts)
            for (int bar = 0; bar < static_cast<int>(bars); ++bar)
                for (int i = 0; i < static_cast<int>(size); ++i)
                    known.beats.push_back(at), known.position.push_back(i), at += 60.0 / bpm;
        const auto song = work.getChildFile(tx(name) + ".wav");
        pipo::writeWav(toPath(song), synth::bars(known.beats, known.position, at + 1, 44100, 11), pipo::WavFormat::Pcm24);
        Controller::Config config{model, work.getChildFile("sencillo").getChildFile(name)};
        config.tracker = [known] { return std::make_unique<KnownTracker>(known); };
        return std::pair{config, song};
    };
    {
        const auto [config, song] = make("Canción tranquila", {{40, 135, 4}});
        PluginProcessor p(config);
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        save(*editor, "60-guia");
        editor->showGuide(false);
        save(*editor, "61-vacio");
        auto& c = p.controller();
        c.loadSong(song);
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "62-cargada", false, [&] { editor->panel().setOpen(false); });
        c.process();
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "63-resultado-cerrado", true, [&] { editor->panel().setOpen(false); });
        save(*editor, "64-revisar-0", false, [&] {
            editor->setViewResult(false);
            editor->panel().show(PanelTab::review);
        });
        editor->panel().setOpen(false);
        editor->setViewResult(false);
        save(*editor, "65-arrastrando", false, [&] {
            editor->showRange(10, 16);
            const auto lines = c.snapshot().barLines;
            editor->waveform().previewBarDrag(8, lines[8].time + 60.0 / 135);
        });
        editor->waveform().previewBarDrag(-1, 0);
        save(*editor, "66-compas-elegido", false, [&] {
            editor->showRange(10, 16);
            editor->waveform().selectBars(9, 9);
        });
        editor->waveform().clearBars();
        c.moveBar(c.snapshot().barLines[8].time, c.snapshot().barLines[8].time + 0.2);
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "67-movido-sin-actualizar", false, [&] { editor->showRange(10, 16); });
        save(*editor, "67b-elegido-movido", false, [&] {
            editor->showRange(10, 16);
            editor->waveform().selectBars(9, 9);
        });
        editor->waveform().clearBars();
        save(*editor, "68-marcando", false, [&] {
            editor->startTapping(20);
            for (int i = 0; i < 3; ++i) editor->tapAt(22 + 1.78 * i);
        });
        editor->cancelTapping();
        const auto lines = c.snapshot().barLines;
        save(*editor, "69-marcado-confirmar", false, [&] {
            editor->startTapping(20);
            for (int i = 12; i < 18; ++i) editor->tapAt(lines[static_cast<std::size_t>(i)].time + 0.12);
            editor->finishTapping();
        });
        editor->cancelTapping();
        Preferences preferences(config.dataFolder);
        preferences.set("pulsos", 1);
        editor->waveform().setShowBeats(true);
        save(*editor, "70-ver-pulsos", false, [&] {
            editor->showRange(10, 8);
            editor->waveform().selectMarker(22);
        });
        editor->waveform().setShowBeats(false);
        save(*editor, "71-ajustes-avanzados", false, [&] {
            editor->panel().show(PanelTab::review);
            editor->panel().review().setAdvancedOpen(true);
        });
        editor->panel().review().setAdvancedOpen(false);
    }
    {
        const auto [config, song] = make("Canción con un frenazo", {{16, 120, 4}, {1, 90, 4}, {16, 120, 4}});
        PluginProcessor p(config);
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
        auto& c = p.controller();
        c.loadSong(song);
        c.waitForIdle(60000);
        c.process();
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "72-revisar-1", true, [&] { editor->panel().show(PanelTab::review); });
    }
    {
        const auto [config, song] = make("Canción difícil", {{8, 120, 4}, {1, 120, 3}, {8, 120, 4}, {1, 90, 4}, {8, 120, 4},
                                                            {10, 96, 4}, {6, 120, 4}, {1, 120, 6}, {8, 120, 4}, {1, 100, 4},
                                                            {6, 120, 4}});
        PluginProcessor p(config);
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
        auto& c = p.controller();
        c.loadSong(song);
        c.waitForIdle(60000);
        c.process();
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "73-revisar-muchas", true, [&] { editor->panel().show(PanelTab::review); });
        save(*editor, "74-revisar-mas", false, [&] {
            editor->setViewResult(false);
            editor->panel().show(PanelTab::review);
            const auto rows = editor->panel().review().rows();
            for (auto* r : rows)
                if (r->item().kind == ReviewItem::Kind::tempo) {
                    if (!r->expanded()) editor->panel().review().expand(r->item().key);
                    break;
                }
        });
        save(*editor, "75-escuchando", false, [&] {
            editor->stopListening();
            const auto rows = editor->panel().review().rows();
            if (rows.size() > 1) editor->listen(rows[1]->item().key, rows[1]->item().from, rows[1]->item().to);
        });
        editor->stopListening();
        c.setRespectChanges(true);
        c.waitForIdle(60000);
        editor->refresh();
        save(*editor, "76-respetar-cambios", true, [&] { editor->panel().show(PanelTab::review); });
    }
}

// Secciones en la linea de tempo, seleccion, menus y jalar audio.
void arrangeStates(const juce::File& work, const juce::File& model) {
    KnownTracker known;
    double at = 0.6;
    for (const auto& [bars, from, to] : {std::array<double, 3>{16, 120, 120}, {3, 112, 94}, {14, 120, 120}})
        for (int n = 0; n < static_cast<int>(bars) * 4; ++n) {
            known.beats.push_back(at), known.position.push_back(n % 4);
            at += 60.0 / (from + (to - from) * (n + 0.5) / (bars * 4));
        }
    auto played = known.beats;
    played[26] += 0.05;
    const auto song = work.getChildFile(tx("Canción que frena.wav"));
    pipo::writeWav(toPath(song), synth::bars(played, known.position, at + 1, 44100, 11), pipo::WavFormat::Pcm24);
    Controller::Config config{model, work.getChildFile("arreglo")};
    config.tracker = [known] { return std::make_unique<KnownTracker>(known); };
    PluginProcessor p(config);
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->showGuide(false);
    auto& c = p.controller();
    c.loadSong(song);
    c.waitForIdle(60000);
    c.process();
    c.waitForIdle(60000);
    editor->refresh();
    auto& wave = editor->waveform();
    const auto settle = [&] {
        c.waitForIdle(60000);
        if (!c.snapshot().result) c.process();
        c.waitForIdle(60000);
        editor->refresh();
    };
    const auto mouse = [&](juce::Point<float> where) {
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now = juce::Time::getCurrentTime();
        wave.mouseMove({source, where, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &wave, &wave, now, where, now, 0, false});
    };
    const float lane = kRuler + kLaneH / 2.0f;
    const auto clean = [&] {
        juce::PopupMenu::dismissAllActiveMenus();
        wave.clearBars();
        wave.setModel(wave.model());
        mouse({-10, -10});
    };
    const auto view = [&](double from = 24, double length = 24) { editor->showRange(from, length); };
    const auto sectionBox = [&] {
        for (const auto& e : c.snapshot().sections)
            if (!e.metre) return std::pair{wave.sectionBox(e.id), e.id};
        return std::pair{juce::Rectangle<float>(), 0.0};
    };
    const auto shot = [&](const char* name, const std::function<void()>& prepare) {
        save(*editor, name, false, [&] {
            clean();
            prepare();
        });
        clean();
    };
    shot("80-resultado", [&] { editor->panel().setOpen(false); view(); });
    shot("81-revisar-frenazo", [&] { editor->panel().show(PanelTab::review); view(); });
    editor->panel().setOpen(false);
    shot("82-borde-hover", [&] {
        view();
        mouse({sectionBox().first.getX(), lane});
    });
    shot("83-borde-arrastrando", [&] {
        view();
        wave.previewSection(sectionBox().second, 15, 20);
    });
    shot("84-tira-seleccion", [&] {
        view();
        wave.selectBars(18, 21);
    });
    shot("85-tira-tempo", [&] {
        view();
        editor->addMarkerAt(24);
    });
    shot("86-menu-golpe", [&] {
        view(28, 8);
        wave.onContext({wave.getWidth() * 0.4f, wave.getHeight() * 0.55f});
    });
    shot("87-menu-compas", [&] {
        view();
        wave.selectBars(18, 20);
        wave.onContext({wave.barSelectionBox().getCentreX(), wave.getHeight() * 0.3f});
    });
    shot("88-menu-seccion", [&] {
        view();
        wave.onContext({sectionBox().first.getCentreX(), lane});
    });
    const double hit = played[26];
    const auto xOfHit = [&] {
        const double from = wave.model().toView(hit) - 2;
        editor->showRange(from, 5);
        return static_cast<float>(2.0 / 5 * wave.getWidth());
    };
    shot("89-golpe-hover", [&] {
        const float x = xOfHit();
        mouse({x, wave.getHeight() * 0.6f});
    });
    shot("90-golpe-arrastrando", [&] {
        xOfHit();
        wave.previewPull(hit, wave.nearestLine(wave.model().toView(hit), 1));
    });
    editor->pull(hit, wave.nearestLine(wave.model().toView(hit), 1), true);
    settle();
    shot("91-golpe-jalado", [&] { xOfHit(); });
    shot("92-compas-3-4", [&] {
        view();
        c.setMarker(-1, 24, 28, 120, static_cast<int>(pipo::Metre::threeFour));
        settle();
        view();
    });
    c.setRespectChanges(true);
    settle();
    shot("93-respetando", [&] { view(); });
    save(*editor, "94-cancion-original", false, [&] {
        clean();
        editor->setViewResult(false);
        view();
    });
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const juce::ScopedJuceInitialiser_GUI gui;
    folder = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String::fromUTF8(argv[1]));
    const auto work = folder.getChildFile("trabajo");
    work.deleteRecursively();
    work.createDirectory();

    // Cancion sintetica de dos minutos con un compas de 2 y un tramo sin pulso.
    const auto beats = synth::beatTimes({}, 0.6, 120);
    std::vector<int> position;
    for (int bar = 0; position.size() < beats.size(); ++bar)
        for (int i = 0; i < (bar == 9 || bar == 22 ? 2 : 4); ++i) position.push_back(i);
    position.resize(beats.size());
    const auto song = work.getChildFile(tx("Canción de prueba.wav"));
    pipo::writeWav(toPath(song), synth::bars(beats, position, 120, 44100, 11, 76, 96), pipo::WavFormat::Pcm24);

#ifdef PIPO_TEST_MODEL
    const juce::File model(PIPO_TEST_MODEL);
#else
    const juce::File model;
#endif
    if (argc > 2 && juce::String(argv[2]) == "arreglo") {
        arrangeStates(work, model);
        return 0;
    }
    if (argc > 2 && juce::String(argv[2]) == "tempo") {
        tempoStates(work, model);
        return 0;
    }
    if (argc > 2 && juce::String(argv[2]) == "sencillo") {
        simpleStates(work, model);
        return 0;
    }
    arrangeStates(work, model);
    simpleStates(work, model);
    lyricStates(work, song, model);
    if (argc > 2 && juce::String(argv[2]) == "letra") return 0;
    tempoStates(work, model);
    {
        PluginProcessor p({model, work.getChildFile("datos")});
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
        save(*editor, "01-vacio");
        auto& c = p.controller();
        c.loadSong(song);
        c.waitForIdle(60000);
        editor->refresh();
        editor->panel().show(PanelTab::chords);
        c.player().seek(12.0);
        save(*editor, "02-acordes", false, [&] { editor->showRange(0, 40); });
        editor->panel().show(PanelTab::review);
        save(*editor, "03-compases", false, [&] { editor->showRange(0, 60); });
        if (const auto bars = c.snapshot().bars; !bars.empty()) {
            editor->panel().review().startEdit(ReviewPane::Edit::move, bars[0].id);
            save(*editor, "03b-mover", false, [&] { editor->showRange(0, 60); });
        }
        editor->panel().review().finishEdit(false);
        c.acceptAllBars();
        save(*editor, "03c-aceptadas", false, [&] { editor->showRange(0, 60); });
        c.undo();
        editor->panel().show(PanelTab::review);
        save(*editor, "04-avisos", false, [&] { editor->showRange(0, 1000); });
        editor->panel().show(PanelTab::chords);
        save(*editor, "05-marcadores", false, [&] {
            editor->showRange(10, 7);
            editor->waveform().selectMarker(22);
        });
        c.setCountIn(2);
        c.process();
        c.waitForIdle(60000);
        c.player().seek(20.0);
        c.player().setMetronome(true);
        editor->refresh();
        save(*editor, "06-resultado-cuenta", true, [&] {
            editor->showRange(0, 40);
            editor->waveform().select(16, 32);
        });
        editor->panel().show(PanelTab::review);
        save(*editor, "07-resultado-compases", true, [&] {
            editor->waveform().select(0, 0);
            editor->showRange(0, 70);
        });
        // Notas sueltas, C-D-E, transporte.
        Preferences preferences(work.getChildFile("datos"));
        preferences.set("notas", 1);
        preferences.set("latino", 0);
        editor->panel().show(PanelTab::chords);
        c.setDisplayShift(2, 0);
        save(*editor, "08-notas-cde", true, [&] { editor->showRange(10, 20); });
        preferences.set("notas", 0);
        preferences.set("latino", 1);
        preferences.set("panelAbierto", 0);
        c.setDisplayShift(0, 0);
        c.setMetre(static_cast<int>(pipo::Metre::sixEight));
        c.waitForIdle(60000);
        save(*editor, "09-panel-cerrado-6-8", false, [&] { editor->showRange(10, 12); });
        preferences.set("panelAbierto", 1);
        c.setMetre(0);
        c.waitForIdle(60000);
        c.addStems({song.getSiblingFile("no_existe.wav")});
        c.waitForIdle(60000);
        save(*editor, "10-error-pista");
        c.loadSong(song);
        save(*editor, "11-trabajando");
        c.waitForIdle(60000);
    }
    {
        // Como plugin en un DAW que da el tempo del proyecto, y sin el modelo de IA.
        PluginProcessor p({work.getChildFile("sin_modelo.onnx"), work.getChildFile("datos")});
        FixedTempo head;
        p.setPlayHead(&head);
        p.prepareToPlay(44100, 512);
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        p.processBlock(buffer, midi);
        p.controller().loadSong(song);
        p.controller().waitForIdle(60000);
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
        save(*editor, "12-daw-sin-modelo");
        // Estado como en la app independiente.
        p.showAudioSettings = [] {};
        editor.reset();
        editor.reset(static_cast<PluginEditor*>(p.createEditor()));
        editor->showGuide(false);
        editor->panel().show(PanelTab::review);
        save(*editor, "13-app");
    }
    return 0;
}
