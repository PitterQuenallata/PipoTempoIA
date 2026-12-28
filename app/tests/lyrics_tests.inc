// Letra: limpieza, alineado, ediciones, mapeo, exportaciones, estado, descarga y trabajos.
// Ninguna prueba necesita el modelo grande salvo lyr_real, que se marca como omitida sin el.

// --- Ayudas ---

std::vector<HeardSegment> heardAt(const juce::String& text, double start, double step, float confidence = 0.9f) {
    std::vector<HeardSegment> out;
    double at = start;
    for (const auto& line : juce::StringArray::fromTokens(text, "|", "")) {
        HeardSegment s;
        for (const auto& w : juce::StringArray::fromTokens(line.trim(), " ", "")) {
            s.words.push_back({w, at, at + step * 0.8, confidence});
            at += step;
        }
        out.push_back(s);
        at += step;
    }
    return out;
}

struct FakeControl {
    std::vector<HeardSegment> result;
    std::atomic<bool> block{false}, fail{false};
    std::atomic<int> started{0}, running{0}, most{0}, destroyed{0};
};

class FakeTranscriber : public Transcriber {
public:
    explicit FakeTranscriber(std::shared_ptr<FakeControl> c) : c_(std::move(c)) {}
    ~FakeTranscriber() override { ++c_->destroyed; }
    std::vector<HeardSegment> run(const pipo::AudioBuffer&, const pipo::Job& job) override {
        ++c_->started;
        const int now = ++c_->running;
        for (int seen = c_->most; now > seen && !c_->most.compare_exchange_weak(seen, now);) {}
        struct Leave {
            std::atomic<int>& n;
            ~Leave() { --n; }
        } leave{c_->running};
        for (int i = 0; i < 20 || c_->block; ++i) {
            job.report(std::min(0.9, i / 20.0));
            juce::Thread::sleep(5);
        }
        if (c_->fail) throw pipo::Error("fallo de mentira");
        return c_->result;
    }

private:
    std::shared_ptr<FakeControl> c_;
};

// Un modelo "instalado" de mentira: unos bytes con su tamaño exacto.
Controller::Config lyricsConfig(const std::shared_ptr<FakeControl>& fake, const juce::String& data = "datos") {
    Controller::Config c{modelFile(), work.getChildFile(data)};
    c.lyricsModel = {"http://127.0.0.1:1/no", "modelo.bin", "", 16};
    c.transcriber = [fake](const juce::File&) { return std::make_unique<FakeTranscriber>(fake); };
    c.dataFolder.getChildFile("models").createDirectory();
    c.dataFolder.getChildFile("models").getChildFile("modelo.bin").replaceWithText("0123456789abcdef", false, false, nullptr);
    return c;
}

std::shared_ptr<FakeControl> fakeSong() {
    auto fake = std::make_shared<FakeControl>();
    fake->result = heardAt(tx("Cantaré al Señor por siempre | su diestra es todo poder |"
                              " Ha echado a la mar quien los perseguía | jinete y caballo echó a la mar"),
                           4.0, 0.6);
    return fake;
}

void transcribeAndWait(Controller& c) {
    c.transcribe();
    wait(c, "letra");
}

// --- Limpieza y alineado ---

void testLyrClean() {
    const std::vector<float> none;
    // Frases inventadas, marcas y repeticiones implausibles.
    auto segments = heardAt(tx("Gloria a Dios | Subtítulos realizados por la comunidad de Amara.org | [Música] | ♪ | Amén"), 1, 0.5);
    auto clean = cleanSegments(segments, none, 0);
    juce::String all;
    for (const auto& s : clean)
        for (const auto& w : s.words) all << w.text << " ";
    check(all.trim() == tx("Gloria a Dios Amén"), "quita creditos inventados y marcas: " + all);
    std::vector<HeardSegment> loop(1);
    for (int i = 0; i < 30; ++i) loop[0].words.push_back({i % 2 ? "no" : "oh", 1 + i * 0.02, 1 + i * 0.02 + 0.02, 0.9f});
    clean = cleanSegments(loop, none, 0);
    check(clean.size() == 1 && clean[0].words.size() == 4, "bucle demasiado rapido: queda " + juce::String(clean.empty() ? 0 : clean[0].words.size()));
    clean = cleanSegments(heardAt("santo santo santo santo santo", 1, 0.8), none, 0);
    check(clean.size() == 1 && clean[0].words.size() == 5, "una repeticion cantada se conserva");
    juce::String many;
    for (int i = 0; i < 16; ++i) many << "gracias por todo |";
    clean = cleanSegments(heardAt(many, 1, 0.4), none, 0);
    std::size_t words = 0;
    for (const auto& s : clean) words += s.words.size();
    check(words == 12 && clean[0].words[0].doubtful(), "16 veces lo mismo: se recorta y se marca (" + juce::String(words) + ")");
    // Un verso entero repetido a toda velocidad al final (visto en un final instrumental).
    std::vector<HeardSegment> tail = heardAt("actuando con fe y esperanza lograras el mundo cambiar hoy", 10, 0.5);
    for (int r = 0; r < 12; ++r)
        for (auto& s : heardAt("actuando con fe y esperanza lograras el mundo cambiar hoy", 20 + r * 0.3, 0.02)) tail.push_back(s);
    words = 0;
    for (const auto& s : cleanSegments(tail, {}, 0)) words += s.words.size();
    check(words <= 30, "un verso en bucle se recorta (quedan " + juce::String(words) + " de 130)");
    // Palabras sobre silencio.
    std::vector<float> mono(16000 * 20, 0.0f);
    for (std::size_t i = 0; i < 16000 * 8; ++i) mono[i] = 0.3f * std::sin(0.1f * static_cast<float>(i));
    clean = cleanSegments(heardAt("uno dos | tres cuatro", 2, 1), mono, 16000);
    auto late = heardAt("gracias", 15, 1);
    check(cleanSegments(late, mono, 16000).empty() && clean.size() == 2, "nada de texto sobre el silencio");
    // Lineas: parte en frases y silencios, y marca las dudosas.
    auto two = heardAt("Porque de tal manera amó Dios. Al mundo entero", 1, 0.4);
    two[0].words[2].confidence = 0.2f;
    const auto lyrics = linesFrom(two);
    check(lyrics.lines.size() == 2 && lyrics.lines[0].words[2].doubtful() && lyrics.heard.size() == 9, "lineas y dudosas");
}

void testLyrAlign() {
    const auto lyrics = linesFrom(heardAt(tx("cantare al senor por siempre | su diestra es todo poder |"
                                             " lala lala | cantare al senor por siempre"),
                                          10, 0.5));
    const auto heard = lyrics.heard;
    const auto out = alignLyrics(tx("[Coro]\nDo Sol Lam Fa\nCantaré al Señor por siempre,\nsu diestra es todo poder\n"
                                    "esta línea no está en la canción\nCoro:\nCantaré al Señor por siempre"),
                                 heard);
    check(out.lines.size() == 4, "ignora titulos y acordes: " + juce::String(out.lines.size()) + " lineas");
    if (out.lines.size() != 4) return;
    check(out.lines[0].text() == tx("Cantaré al Señor por siempre,") && std::abs(out.lines[0].start - 10) < 1e-6, "primera linea en su sitio");
    check(std::abs(out.lines[1].start - heard[5].start) < 1e-6, "segunda linea en su sitio");
    bool invented = false;
    for (const auto& w : out.lines[2].words) invented = invented || w.timed();
    check(!out.lines[2].timed() && !invented && untimedLines(out) == 1, "la que no casa queda sin hora, sin inventar");
    check(out.lines[3].timed() && out.lines[3].start > out.lines[1].start + 1.5, "el coro repetido va a la repeticion");
    // Una palabra distinta toma la hora de la oida y se marca; una de mas no recibe hora.
    const auto fixed = alignLyrics(tx("Cantaré al Señor muy por siempre\nsu diestra es gran poder"), heard);
    check(fixed.lines.size() == 2 && !fixed.lines[0].words[3].timed() && fixed.lines[1].words[3].timed() &&
              fixed.lines[1].words[3].doubtful(),
          "palabra de mas sin hora; palabra cambiada marcada");
    check(untimedLines(alignLyrics("completamente otra cosa distinta", heard)) == 1, "texto ajeno: sin hora");
    check(alignLyrics("hola", {}).lines.size() == 1 && !alignLyrics("hola", {}).lines[0].timed(), "sin nada oido");
    check(syllableStarts("diestra") == std::vector<int>({0, 4}) && syllableStarts("poder") == std::vector<int>({0, 2}) &&
              syllableStarts(tx("día")) == std::vector<int>({0, 2}) && syllableStarts("quien") == std::vector<int>({0}),
          "silabas");
}

// --- Ediciones, deshacer y estado ---

void testLyrEdit() {
    const auto song = writeSong("cancion.wav", music());
    auto fake = fakeSong();
    Controller c(lyricsConfig(fake));
    loadAndWait(c, song);
    check(c.snapshot().lyricsModel && !c.snapshot().lyrics, "modelo presente, letra sin sacar");
    check(fake->started == 0, "nunca se saca sola");
    transcribeAndWait(c);
    auto s = c.snapshot();
    check(s.lyrics && s.lyrics->lines.size() == 4 && s.lyricsError.isEmpty(), "letra sacada: " + s.lyricsError);
    check(fake->destroyed == 1, "el modelo se libera al terminar");
    if (!s.lyrics) return;
    const auto original = *s.lyrics;
    const auto lines = [&] { return c.snapshot().lyrics->lines; };
    check(c.editLyricLine(0, tx("Cantaré a mi Señor por siempre")), "editar texto");
    check(lines()[0].words.size() == 6 && lines()[0].words[0].start == original.lines[0].words[0].start &&
              lines()[0].words[5].start == original.lines[0].words[4].start && lines()[0].start == original.lines[0].start,
          "editar conserva las horas");
    check(c.splitLyricLine(0, 3) && lines().size() == 5 && lines()[1].start == lines()[1].words[0].start, "partir");
    check(c.joinLyricLine(0) && lines().size() == 4 && lines()[0].words.size() == 6, "unir");
    check(c.deleteLyricLine(1) && lines().size() == 3, "borrar");
    const double before = lines()[0].start;
    check(c.shiftLyrics(0, 0.1) && std::abs(lines()[0].start - before - 0.1) < 1e-9 && lines()[1].start == original.lines[2].start,
          "mover una linea");
    check(c.shiftLyrics(-1, -100) && std::abs(lines()[0].start) < 1e-9 &&
              std::abs((lines()[1].start - lines()[0].start) - (original.lines[2].start - before - 0.1)) < 1e-9,
          "mover todo sin pasar del principio ni perder distancias");
    check(c.setLyricLineStart(1, 20.0) && std::abs(lines()[1].start - 20) < 1e-9 && std::abs(lines()[1].words[0].start - 20) < 1e-9,
          "Aqui mueve la linea y sus palabras");
    for (int i = 0; i < 7; ++i) c.undo();
    check(*c.snapshot().lyrics == original, "deshacer vuelve a la letra original");
    c.redo();
    check(c.snapshot().lyrics->lines[0].words.size() == 6, "rehacer");
    c.undo();
    c.restoreAll();
    check(c.snapshot().lyrics != nullptr, "Restaurar no borra la letra");
    check(!c.pasteLyrics("[Coro]"), "pegar solo titulos no cambia nada");
    check(c.pasteLyrics(tx("Cantaré al Señor por siempre\nalgo que nadie canta aquí")), "pegar");
    s = c.snapshot();
    check(s.lyrics->lines.size() == 2 && !s.lyrics->lines[1].timed() && s.lyricsNotice.contains("1 de 2"), "aviso: " + s.lyricsNotice);
    check(c.setLyricLineStart(1, 30) && c.snapshot().lyrics->lines[1].timed(), "una linea sin hora se coloca a mano");
    // La letra no toca el audio ni invalida el resultado.
    s = processAndWait(c, 111);
    c.editLyricLine(0, "otra cosa");
    wait(c);
    check(c.snapshot().result == s.result, "editar la letra no rehace el resultado");
}

void testLyrState() {
    const auto song = writeSong("cancion.wav", music());
    auto fake = fakeSong();
    fake->result[0].words[1].confidence = 0.2f;
    juce::String state;
    Lyrics saved;
    {
        Controller c(lyricsConfig(fake));
        loadAndWait(c, song);
        transcribeAndWait(c);
        c.editLyricLine(1, tx("“Ñandú” & <señal> \"única\""));
        saved = *c.snapshot().lyrics;
        state = c.saveState();
    }
    Controller c(lyricsConfig(fake));
    c.restoreState(state);
    wait(c);
    const auto s = c.snapshot();
    check(s.lyrics && s.lyrics->lines.size() == saved.lines.size(), "recupera la letra");
    if (!s.lyrics) return;
    double worst = 0;
    bool same = s.lyrics->heard.size() == saved.heard.size();
    for (std::size_t i = 0; i < saved.lines.size(); ++i) {
        same = same && s.lyrics->lines[i].text() == saved.lines[i].text();
        worst = std::max(worst, std::abs(s.lyrics->lines[i].start - saved.lines[i].start));
    }
    check(same && worst < 0.002 && s.lyrics->lines[0].words[1].doubtful(), "mismo texto, horas y dudas");
    check(c.saveState() == state, "ida y vuelta identica");
    check(state.contains("version=\"3\""), "sigue siendo la version 3");
    check(fake->started == 1, "abrir el proyecto no vuelve a sacar la letra");
    // Estados sin letra.
    juce::XmlElement xml("pipoTempoIA");
    xml.setAttribute("version", 3);
    xml.setAttribute("song", song.getFullPathName());
    c.restoreState(xml.toString());
    wait(c);
    check(!c.snapshot().lyrics && c.snapshot().analysis, "un estado sin letra se abre igual");
    // Un estado grande con letra pasa por el procesador.
    PluginProcessor p(lyricsConfig(fake));
    p.setStateInformation(state.toRawUTF8(), static_cast<int>(state.getNumBytesAsUTF8()));
    wait(p.controller());
    juce::MemoryBlock block;
    p.getStateInformation(block);
    check(block.toString() == state, "a traves del plugin");
}

// --- Mapeo a la vista y exportaciones ---

void testLyrMap() {
    const auto song = writeSong("cancion.wav", music());
    auto fake = std::make_shared<FakeControl>();
    fake->result = heardAt("uno dos tres cuatro | cinco seis siete ocho | nueve diez once doce", 8.0, 0.54);
    Controller c(lyricsConfig(fake));
    loadAndWait(c, song);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    transcribeAndWait(c);
    auto s = c.snapshot();
    if (!s.lyrics || s.lyrics->lines.size() != 3) return check(false, "no hay letra");
    const auto original = viewLyrics(s, false);
    check(original.size() == 3 && original[0].start == s.lyrics->lines[0].start && original[0].words.size() == 4, "vista original");
    s = processAndWait(c, 100);
    auto places = viewLyrics(s, true);
    const auto at = [&s](double t) {
        const auto& m = s.result->mapping;
        return (m.map.beatAt(t) - m.firstBeat + m.leadBeats) * 60.0 / m.targetBpm;
    };
    check(places.size() == 3 && std::abs(places[0].start - at(8.0)) < 1e-6 &&
              std::abs(places[2].words[3].start - at(s.lyrics->lines[2].words[3].start)) < 1e-6,
          "sigue el mapa de tempo");
    // Borrar el tramo de la segunda linea: desaparece y la tercera se adelanta.
    const double period = 60.0 / 100, third = places[2].start;
    const double from = std::floor(places[1].start / period), to = std::ceil(places[1].end / period);
    check(to * period <= third + 1e-6, "hay hueco para el recorte");
    check(c.addClip({ClipOp::Type::remove, from, to, 0}), "borrar tramo");
    wait(c);
    s = c.snapshot();
    places = viewLyrics(s, true);
    check(places.size() == 2 && places[1].line == 2 && std::abs(places[1].start - (third - (to - from) * period)) < 0.02,
          "una seccion borrada no sale y lo demas se corre");
    check(!lyricsExport(s, LyricExport::lrc, true, true, false).contains("cinco") &&
              lyricsExport(s, LyricExport::lrc, false, true, false).contains("cinco") &&
              lyricsExport(s, LyricExport::txt, true, true, false).contains("cinco"),
          "exportar: el resultado no la lleva; original y texto si");
    c.undo();
    wait(c);
    s = c.snapshot();
    places = viewLyrics(s, true);
    check(places.size() == 3, "deshacer la recupera");
    // Cortar a media linea deja solo las palabras que suenan.
    const double middle = std::floor(places[1].words[2].start / period);
    check(c.addClip({ClipOp::Type::remove, std::floor(places[1].start / period) - 1, middle, 0}), "cortar media linea");
    wait(c);
    places = viewLyrics(c.snapshot(), true);
    const auto cut = std::find_if(places.begin(), places.end(), [](const ViewLine& v) { return v.line == 1; });
    check(cut != places.end() && cut->words.size() < 4 && !cut->words.empty(), "quedan solo las que suenan");
    c.undo();
    wait(c);
    // Agrandar un compas repite audio: la linea repetida sale dos veces.
    s = c.snapshot();
    const auto& grid = s.grid;
    const auto& map = s.beats->analysis.map;
    const int size = grid.beatsPerBar;
    const double beat = map.beatAt(s.lyrics->lines[1].start) - grid.firstBeat + grid.leadBeats;
    const int after = static_cast<int>(std::llround((std::floor(beat / size) + 2) * size + grid.firstBeat - grid.leadBeats));
    c.addBarFix(after, 2, 3);
    wait(c);
    c.process();
    wait(c);
    s = c.snapshot();
    if (!s.result) return check(false, "no hay resultado con compas agrandado: " + s.error);
    places = viewLyrics(s, true);
    int twice = 0, total = 0;
    for (const auto& v : places) twice += v.line == 1, ++total;
    check(!s.result->pieces.empty() && total >= 4 && twice + static_cast<int>(std::count_if(places.begin(), places.end(), [](const ViewLine& v) { return v.line == 2; })) >= 3,
          "lo repetido aparece otra vez (" + juce::String(total) + " apariciones)");
    bool ordered = true;
    for (std::size_t i = 1; i < places.size(); ++i) ordered = ordered && places[i].start >= places[i - 1].start;
    check(ordered && places.back().end <= s.result->audio->duration() + 1e-6, "en orden y dentro del audio");
}

void testLyrExport() {
    const auto song = barSong("acordes.wav", 0);
    auto fake = std::make_shared<FakeControl>();
    fake->result = heardAt(tx("Cantaré al Señor | su diestra es poder"), 4.0, 0.9);
    Controller c(lyricsConfig(fake));
    loadAndWait(c, song.file);
    transcribeAndWait(c);
    c.pasteLyrics(tx("Cantaré al Señor\nsu diestra es poder\nlínea fantasma sin sitio"));
    auto s = c.snapshot();
    if (!s.lyrics) return check(false, "no hay letra");
    const auto txt = lyricsExport(s, LyricExport::txt, false, true, false);
    check(txt == tx("Cantaré al Señor\nsu diestra es poder\nlínea fantasma sin sitio\n"), "TXT");
    const auto lrc = lyricsExport(s, LyricExport::lrc, false, true, false);
    check(lrc.contains(tx("[00:04.00]Cantaré al Señor")) && lrc.contains("original") && !lrc.contains("fantasma"), "LRC original:\n" + lrc);
    const auto srt = lyricsExport(s, LyricExport::srt, false, true, false);
    check(srt.startsWith("1\n00:00:04,000 --> 00:00:0") && srt.contains("\n2\n") && !srt.contains("\n3\n"), "SRT");
    check(lyricsExport(s, LyricExport::lrc, true, true, false) == lrc, "sin resultado, los tiempos son los del original");
    const auto sheet = lyricsExport(s, LyricExport::chords, false, true, false);
    const auto lines = juce::StringArray::fromLines(sheet);
    const int at = lines.indexOf(tx("Cantaré al Señor"));
    check(at > 0 && lines[at - 1].containsAnyOf("DRMFSL") && lines[at - 1].length() <= lines[at].length() + 12 && sheet.contains("Tono: ") &&
              sheet.contains(tx("Líneas sin hora")),
          "hoja con acordes:\n" + sheet);
    const auto english = lyricsExport(s, LyricExport::chords, false, false, true);
    check(!english.contains("Sol") && english != sheet, "nombres C-D-E y simplificados");
    c.setDisplayShift(2, 3);
    const auto capo = lyricsExport(c.snapshot(), LyricExport::chords, false, true, false);
    check(capo.contains("Cejilla: traste 3") && capo != sheet, "transporte y cejilla");
    c.setDisplayShift(0, 0);
    s = processAndWait(c, 90);
    const auto processed = lyricsExport(s, LyricExport::lrc, true, true, false);
    check(processed != lrc && processed.contains("90 BPM"), "LRC con los tiempos del resultado");
    const auto midi = work.getChildFile("letra.mid");
    check(writeMidi(s, true, midi), "MIDI");
    juce::MidiFile file;
    juce::FileInputStream in(midi);
    check(file.readFrom(in) && file.getNumTracks() == 1, "se lee");
    juce::String sung;
    double first = -1;
    for (const auto* e : *file.getTrack(0))
        if (e->message.isTextMetaEvent() && e->message.getMetaEventType() == 5) {
            if (first < 0) first = e->message.getTimeStamp();
            sung << e->message.getTextFromTextMetaEvent();
        }
    check(sung.trim() == tx("Cantaré al Señor su diestra es poder"), "eventos de letra: " + sung);
    const auto places = viewLyrics(s, true);
    const double expected = places.empty() ? -1 : places[0].start * 90 / 60 * s.metre.quartersPerBeat * 960;
    check(std::abs(first - expected) <= 1.0, "en su tick (" + juce::String(first) + " / " + juce::String(expected) + ")");
}

// --- Descarga, contra un servidor local ---

class TestServer {
public:
    enum Mode { ok, cut, corrupt, missing, stall, noRange };
    explicit TestServer(juce::MemoryBlock data) : data_(std::move(data)) {
        if (!listener_.createListener(0, "127.0.0.1")) std::printf("  no se puede abrir el servidor de prueba\n");
        thread_ = std::thread([this] { serve(); });
    }
    ~TestServer() {
        quit_ = true;
        listener_.close();
        thread_.join();
    }
    juce::String url() { return "http://127.0.0.1:" + juce::String(listener_.getBoundPort()) + "/modelo.bin"; }
    std::atomic<int> mode{ok}, requests{0};
    std::atomic<long long> lastFrom{-1};

private:
    void serve() {
        while (!quit_) {
            std::unique_ptr<juce::StreamingSocket> client(listener_.waitForNextConnection());
            if (!client) break;
            ++requests;
            std::string request;
            char buffer[2048];
            while (request.find("\r\n\r\n") == std::string::npos && client->waitUntilReady(true, 3000) == 1) {
                const int n = client->read(buffer, sizeof(buffer), false);
                if (n <= 0) break;
                request.append(buffer, static_cast<std::size_t>(n));
            }
            const juce::String text(request);
            long long from = 0;
            if (const int at = text.indexOfIgnoreCase("Range: bytes="); at >= 0) from = text.substring(at + 13).getLargeIntValue();
            lastFrom = from;
            const int m = mode;
            const auto size = static_cast<long long>(data_.getSize());
            juce::String head;
            if (m == missing) head = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n";
            else if (from > 0 && m != noRange)
                head << "HTTP/1.1 206 Partial Content\r\nContent-Length: " << (size - from) << "\r\nContent-Range: bytes " << from
                     << "-" << (size - 1) << "/" << size << "\r\n";
            else head << "HTTP/1.1 200 OK\r\nContent-Length: " << size << "\r\n", from = 0;
            head << "Connection: close\r\n\r\n";
            client->write(head.toRawUTF8(), static_cast<int>(head.getNumBytesAsUTF8()));
            if (m == missing) continue;
            juce::MemoryBlock body(static_cast<const char*>(data_.getData()) + from, static_cast<std::size_t>(size - from));
            if (m == corrupt && body.getSize() > 100) static_cast<char*>(body.getData())[100] ^= 1;
            const auto send = m == cut || m == stall ? body.getSize() / 3 : body.getSize();
            for (std::size_t done = 0; done < send && !quit_;) {
                if (client->waitUntilReady(false, 2000) != 1) break; // el socket aceptado no bloquea al escribir
                const int n = client->write(static_cast<const char*>(body.getData()) + done, static_cast<int>(std::min<std::size_t>(65536, send - done)));
                if (n <= 0) continue;
                done += static_cast<std::size_t>(n);
            }
            if (m == stall) // no sigue hasta que se cuelga el cliente
                for (int i = 0; i < 600 && !quit_ && mode == stall; ++i) {
                    if (client->waitUntilReady(true, 20) == 1 && client->read(buffer, sizeof(buffer), false) <= 0) break;
                }
            // Se espera a que el cliente lo recoja (o cuelgue) antes de cerrar.
            else client->waitUntilReady(true, m == cut ? 300 : 1000);
        }
    }

    juce::MemoryBlock data_;
    juce::StreamingSocket listener_;
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

void testLyrDownload() {
    juce::MemoryBlock data(3 * 1024 * 1024);
    juce::Random random(7);
    for (std::size_t i = 0; i < data.getSize(); ++i) static_cast<char*>(data.getData())[i] = static_cast<char>(random.nextInt(256));
    TestServer server(data);
    const auto folder = work.getChildFile("datos");
    Controller::Config conf{modelFile(), folder};
    conf.lyricsModel = {server.url(), "modelo.bin", juce::SHA256(data).toHexString(), static_cast<juce::int64>(data.getSize())};
    std::atomic<long long> space{1LL << 40};
    conf.freeSpace = [&space](const juce::File&) { return static_cast<juce::int64>(space.load()); };
    const auto models = folder.getChildFile("models");
    const auto final = models.getChildFile("modelo.bin"), part = models.getChildFile("modelo.bin.part");
    Controller c(conf);
    check(!c.snapshot().lyricsModel && server.requests == 0, "sin pedirlo no hay ninguna conexion");
    const auto download = [&](bool restart = false) {
        c.downloadLyricsModel(restart);
        wait(c, "descarga");
        return c.snapshot();
    };
    space = 1000;
    auto s = download();
    check(!s.lyricsModel && s.lyricsError.contains("espacio") && server.requests == 0, "sin espacio: " + s.lyricsError);
    space = 1LL << 40;
    server.mode = TestServer::missing;
    s = download();
    check(!s.lyricsModel && s.lyricsError.contains("404"), "error del servidor: " + s.lyricsError);
    server.mode = TestServer::cut;
    s = download();
    check(!s.lyricsModel && s.lyricsError.contains("interrump") && part.getSize() == static_cast<juce::int64>(data.getSize() / 3) &&
              s.lyricsPartial == part.getSize() && !final.exists(),
          "interrumpida: se conserva " + juce::String(part.getSize()) + " - " + s.lyricsError);
    server.mode = TestServer::ok;
    s = download();
    check(s.lyricsModel && final.getSize() == static_cast<juce::int64>(data.getSize()) && !part.exists() &&
              server.lastFrom == static_cast<long long>(data.getSize() / 3) && s.lyricsError.isEmpty(),
          "continua donde quedo (desde " + juce::String(server.lastFrom.load()) + ") " + s.lyricsError);
    juce::MemoryBlock got;
    final.loadFileAsData(got);
    check(got == data, "el archivo es identico");
    const int requests = server.requests;
    download();
    check(server.requests == requests, "ya instalado: no vuelve a conectar");
    c.removeLyricsModel();
    check(!final.exists() && !c.snapshot().lyricsModel, "quitar el modelo");
    server.mode = TestServer::corrupt;
    s = download();
    check(!s.lyricsModel && s.lyricsError.contains("SHA256") && !final.exists() && !part.exists(), "hash malo: se descarta: " + s.lyricsError);
    // Un servidor que no sabe continuar obliga a empezar de cero, sin mezclar.
    server.mode = TestServer::cut;
    download();
    server.mode = TestServer::noRange;
    s = download();
    check(s.lyricsModel && final.getSize() == static_cast<juce::int64>(data.getSize()), "sin Range: empieza de nuevo");
    c.removeLyricsModel();
    // Cancelar con la red parada, y destruir a media descarga.
    server.mode = TestServer::stall;
    c.downloadLyricsModel();
    for (int i = 0; i < 500 && c.lyricsProgress() < 0.2; ++i) juce::Thread::sleep(5);
    check(c.snapshot().lyricsJob == LyricsJob::downloading && c.lyricsProgress() > 0.2, "avanza: " + juce::String(c.lyricsProgress(), 2));
    auto start = juce::Time::getMillisecondCounterHiRes();
    c.cancelLyrics();
    wait(c, "cancelar descarga");
    double ms = juce::Time::getMillisecondCounterHiRes() - start;
    s = c.snapshot();
    check(ms < 2000 && s.lyricsJob == LyricsJob::none && s.lyricsError.isEmpty() && part.getSize() > 0 && !final.exists(),
          "cancelar en " + juce::String(ms, 0) + " ms, sin error y conservando lo bajado");
    server.mode = TestServer::stall;
    {
        Controller other(conf);
        other.downloadLyricsModel(true);
        for (int i = 0; i < 500 && other.lyricsProgress() < 0.2; ++i) juce::Thread::sleep(5);
        start = juce::Time::getMillisecondCounterHiRes();
    }
    ms = juce::Time::getMillisecondCounterHiRes() - start;
    check(ms < 2000, "destruir descargando: " + juce::String(ms, 0) + " ms");
    server.mode = TestServer::ok;
    s = download(true);
    check(s.lyricsModel && server.lastFrom == 0, "empezar de nuevo");
    // Elegir un archivo ya descargado.
    c.removeLyricsModel();
    const auto elsewhere = work.getChildFile("descargado.bin");
    elsewhere.replaceWithData(data.getData(), data.getSize());
    const auto wrong = work.getChildFile("otro.bin");
    wrong.replaceWithText("esto no es");
    const int before = server.requests;
    c.useLyricsModelFile(wrong);
    wait(c);
    check(!c.snapshot().lyricsModel && c.snapshot().lyricsError.contains("no es el modelo") && wrong.existsAsFile(), "archivo equivocado");
    auto bad = data;
    static_cast<char*>(bad.getData())[5] ^= 1;
    const auto tampered = work.getChildFile("tocado.bin");
    tampered.replaceWithData(bad.getData(), bad.getSize());
    c.useLyricsModelFile(tampered);
    wait(c);
    check(!c.snapshot().lyricsModel && c.snapshot().lyricsError.contains("SHA256") && tampered.existsAsFile(), tx("mismo tamaño, otro contenido"));
    c.useLyricsModelFile(elsewhere);
    wait(c);
    check(c.snapshot().lyricsModel && elsewhere.existsAsFile() && server.requests == before, "elegir archivo, sin red");
    check(models.getNumberOfChildFiles(juce::File::findFiles) == 1, "sin restos");
}

// --- Trabajos: cancelar, destruir, varias instancias ---

void testLyrJobs() {
    const auto song = writeSong("cancion.wav", music(20));
    auto fake = fakeSong();
    {
        Controller c(lyricsConfig(fake));
        c.transcribe();
        wait(c);
        check(fake->started == 0, "sin cancion no hay trabajo");
        loadAndWait(c, song);
        fake->block = true;
        c.transcribe();
        for (int i = 0; i < 400 && fake->running == 0; ++i) juce::Thread::sleep(5);
        c.transcribe(); // repetido: no hace nada
        const auto start = juce::Time::getMillisecondCounterHiRes();
        c.cancelLyrics();
        wait(c, "cancelar letra");
        check(juce::Time::getMillisecondCounterHiRes() - start < 1000 && !c.snapshot().lyrics && c.snapshot().lyricsError.isEmpty() &&
                  c.snapshot().lyricsJob == LyricsJob::none && fake->started == 1 && fake->destroyed == 1,
              "cancelar libera y no deja nada");
        // Cambiar de cancion a mitad.
        c.transcribe();
        for (int i = 0; i < 400 && fake->running == 0; ++i) juce::Thread::sleep(5);
        c.loadSong(song);
        wait(c, "otra cancion");
        check(!c.snapshot().lyrics && fake->running == 0, "cargar otra cancion cancela la letra");
        // Mientras se saca la letra se puede procesar.
        c.transcribe();
        const auto s = processAndWaitTempo(c, 111);
        check(s.result && s.lyricsJob == LyricsJob::transcribing, "procesar mientras tanto");
        fake->block = false;
        wait(c);
        check(c.snapshot().lyrics != nullptr && c.snapshot().result == s.result, "y la letra llega despues");
        fake->fail = true;
        transcribeAndWait(c);
        check(c.snapshot().lyricsError.contains("No se pudo sacar la letra") && c.snapshot().lyrics, "un fallo no borra la letra anterior");
        fake->fail = false;
    }
    // Destruir en pleno trabajo.
    fake->block = true;
    for (int ms : {0, 30, 200}) {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        {
            auto p = std::make_unique<PluginProcessor>(lyricsConfig(fake));
            loadAndWait(p->controller(), song);
            std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
            p->controller().transcribe();
            juce::Thread::sleep(ms);
            editor.reset();
            p.reset();
        }
        check(juce::Time::getMillisecondCounterHiRes() - start < 30000, "destruir sacando la letra tras " + juce::String(ms) + " ms");
    }
    check(fake->running == 0, "no queda nada corriendo");
    // Tres instancias: una transcripcion cada vez, y la que espera se puede cancelar.
    fake->block = false;
    fake->most = 0;
    Controller a(lyricsConfig(fake)), b(lyricsConfig(fake)), d(lyricsConfig(fake));
    for (auto* c : {&a, &b, &d}) loadAndWait(*c, song);
    for (auto* c : {&a, &b, &d}) c->transcribe();
    for (auto* c : {&a, &b, &d}) wait(*c, "letra");
    check(a.snapshot().lyrics && b.snapshot().lyrics && d.snapshot().lyrics && fake->most == 1,
          "tres instancias, una cada vez (maximo " + juce::String(fake->most.load()) + ")");
    fake->block = true;
    a.transcribe();
    for (int i = 0; i < 400 && fake->running == 0; ++i) juce::Thread::sleep(5);
    b.transcribe();
    juce::Thread::sleep(100);
    check(b.snapshot().lyricsJob == LyricsJob::waiting, "la segunda espera su turno");
    b.cancelLyrics();
    wait(b, "cancelar en espera");
    check(b.snapshot().lyricsJob == LyricsJob::none && a.snapshot().lyricsJob == LyricsJob::transcribing, "cancelar la que espera");
    a.cancelLyrics();
    wait(a);
    fake->block = false;
}

// La causa de un fallo intermitente de app_instances: varias instancias creando la misma carpeta a la vez.
void testFolders() {
    int failed = 0, repeated = 0;
    for (int round = 0; round < 60; ++round) {
        const auto parent = work.getChildFile("carreras").getChildFile(juce::String(round)).getChildFile("renders");
        std::atomic<int> ready{0};
        std::vector<juce::File> made(8);
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; ++i)
            threads.emplace_back([&, i] {
                ++ready;
                while (ready < 8) std::this_thread::yield();
                made[static_cast<std::size_t>(i)] = claimFolder(parent, "20260101-000000");
            });
        for (auto& t : threads) t.join();
        juce::StringArray names;
        for (const auto& f : made) {
            if (f == juce::File() || !f.isDirectory()) ++failed;
            else if (!names.addIfNotAlreadyThere(f.getFullPathName())) ++repeated;
        }
    }
    check(failed == 0 && repeated == 0, "480 carpetas a la vez: fallidas " + juce::String(failed) + ", repetidas " + juce::String(repeated));
}

// --- El modelo de verdad: omitida si no esta ---

int testLyrReal() {
    auto path = juce::SystemStats::getEnvironmentVariable("PIPO_LYRICS_MODEL", {});
    if (path.isEmpty()) path = PluginProcessor::defaultConfig().dataFolder.getChildFile("models").getChildFile(ModelSpec::lyrics().fileName).getFullPathName();
    const juce::File model(path);
    if (!builtWithWhisper() || model.getSize() != ModelSpec::lyrics().size) {
        std::printf("  OMITIDA: falta el modelo de letra (PIPO_LYRICS_MODEL=ruta)\n");
        return 77;
    }
    const auto transcriber = [&] { return makeWhisperTranscriber(model); };
    // Voz sintetica de macOS, si hay una voz en español.
    const auto aiff = work.getChildFile("voz.aiff");
    juce::ChildProcess say;
    const bool spoke = say.start(juce::StringArray{"/usr/bin/say", "-v", "Paulina", "-o", aiff.getFullPathName(),
                                                   tx("El Señor es mi pastor, nada me faltará.")}) &&
                       say.waitForProcessToFinish(30000) && aiff.getSize() > 10000;
    pipo::AudioBuffer audio = music(12);
    if (spoke) {
        juce::AiffAudioFormat format;
        std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(aiff.createInputStream().release(), true));
        if (reader) {
            juce::AudioBuffer<float> buffer(1, static_cast<int>(reader->lengthInSamples));
            reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
            audio = pipo::AudioBuffer(1, static_cast<std::size_t>(buffer.getNumSamples()), reader->sampleRate);
            std::copy(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples(), audio.channels[0].begin());
        }
    }
    pipo::Job job;
    auto heard = cleanSegments(transcriber()->run(audio, job), audio.mono(), audio.sampleRate);
    const auto lyrics = linesFrom(heard);
    juce::String all;
    for (const auto& w : lyrics.heard) all << foldWord(w.text) << " ";
    std::printf("  oido: %s\n", all.toRawUTF8());
    if (spoke) check(all.contains("pastor") && all.contains("faltara"), "reconoce la frase dicha");
    else std::printf("  (sin voz en español: solo se comprueba que no falla)\n");
    bool ordered = true;
    double last = 0;
    for (const auto& w : lyrics.heard) ordered = ordered && w.start >= last && w.end <= audio.duration() + 0.01, last = w.start;
    check(ordered, "horas en orden y dentro del audio");
    // Cancelar a mitad.
    std::atomic<bool> cancel{false};
    job.cancel = &cancel;
    job.progress = [&cancel](double p) {
        if (p > 0.01) cancel = true;
    };
    bool cancelled = false;
    try {
        transcriber()->run(music(90), job);
    } catch (const pipo::Cancelled&) {
        cancelled = true;
    }
    check(cancelled, "se puede cancelar");
    return failures ? 1 : 0;
}
