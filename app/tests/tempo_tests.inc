// Cambios de tempo y de compas. La verdad sale del generador (instantes y compases), no del detector.

// Una "partitura": pulsos e inicios de compas verdaderos.
struct Score {
    std::vector<double> beats, downs;
    std::vector<bool> down; // por pulso
    double at = 0.5;
    // `bars` compases de `size` pulsos, con el tempo pasando de `from` a `to` pulso a pulso.
    Score& add(int bars, double from, double to = 0, int size = 4) {
        const int n = bars * size;
        for (int i = 0; i < n; ++i) {
            if (i % size == 0) downs.push_back(at);
            down.push_back(i % size == 0);
            beats.push_back(at);
            const double bpm = to > 0 ? from + (to - from) * (i + 0.5) / n : from;
            at += 60.0 / bpm;
        }
        return *this;
    }
    double duration() const { return at + 1.0; }
};

// Lo que "oye" el detector: por defecto la verdad exacta.
struct Heard {
    std::vector<double> beats, downs;
    std::vector<bool> down;
    explicit Heard(const Score& s) : beats(s.beats), downs(s.downs), down(s.down) {}
};

struct PerfectTracker : pipo::BeatTracker {
    Heard heard;
    explicit PerfectTracker(Heard h) : heard(std::move(h)) {}
    pipo::BeatTrackResult track(const pipo::AudioBuffer&, const pipo::TrackOptions&, const pipo::Job&) override {
        pipo::BeatTrackResult r;
        r.engine = "ai";
        for (std::size_t i = 0; i < heard.beats.size(); ++i) {
            pipo::Beat b;
            b.time = heard.beats[i];
            b.weight = 1;
            b.evidence = 1;
            b.downbeat = heard.down[i] ? 0.95 : 0.02;
            r.beats.push_back(b);
        }
        for (double t : heard.downs) r.downbeats.push_back({t, 0.95});
        r.bpm = 60.0 * static_cast<double>(heard.beats.size() - 1) / (heard.beats.back() - heard.beats.front());
        return r;
    }
};

Controller::Config perfectConfig(const Heard& heard) {
    auto c = classicConfig();
    c.tracker = [heard] { return std::make_unique<PerfectTracker>(heard); };
    return c;
}

juce::File scoreSong(const Score& score, const juce::String& name = "cancion.wav") {
    return writeSong(name, synth::clickTrack(score.beats, score.duration(), 44100, 2));
}

// Peor error de los clics de la salida respecto a los instantes esperados, en ms.
double clickError(const pipo::AudioBuffer& a, const std::vector<double>& expected, double from = 0, double to = 1e9) {
    double worst = 0;
    for (double t : expected) {
        if (t < from || t >= to) continue;
        const auto first = static_cast<std::size_t>(std::max(0.0, (t - 0.03) * a.sampleRate));
        const auto last = std::min(a.frames(), static_cast<std::size_t>((t + 0.03) * a.sampleRate));
        float peak = 0;
        std::size_t at = first;
        for (auto i = first; i < last; ++i)
            if (std::abs(a.channels[0][i]) > peak) peak = std::abs(a.channels[0][i]), at = i;
        if (peak < 0.1f) return 1e9;
        const double error = std::abs(static_cast<double>(at) / a.sampleRate - t) * 1000;
        if (error > 1.0 && std::getenv("PIPO_DETALLE")) std::printf("    clic en %.3f s: %.3f ms\n", t, error);
        worst = std::max(worst, error);
    }
    return worst;
}

// Instantes de salida de cada pulso si el pulso i va al tempo bpm(i).
std::vector<double> expectedTimes(std::size_t beats, const std::function<double(std::size_t)>& bpm) {
    std::vector<double> out;
    double at = 0;
    for (std::size_t i = 0; i < beats; ++i) out.push_back(at), at += 60.0 / bpm(i);
    return out;
}

double gridWorst(const pipo::TimeGrid& grid, const std::vector<double>& expected) {
    double worst = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        worst = std::max(worst, std::abs(grid.seconds(static_cast<double>(i)) - expected[i]) * 1000);
    return worst;
}

std::vector<SectionEntry> tempoSections(const Snapshot& s) {
    std::vector<SectionEntry> out;
    for (const auto& e : s.sections)
        if (!e.metre) out.push_back(e);
    return out;
}

juce::String describe(const Snapshot& s) {
    juce::String out;
    for (const auto& e : s.sections)
        out << "[" << (e.metre ? "compas " : "") << e.fromBar << "-" << e.toBar - 1 << " " << (e.metre ? e.beats : e.bpm) << "] ";
    return out.isEmpty() ? juce::String("(ninguno)") : out;
}

// Carga, sin cuenta, y procesa a `target`.
Snapshot prepare(Controller& c, const Score& score, double target) {
    loadAndWait(c, scoreSong(score));
    c.setCountIn(0);
    return processAndWait(c, target);
}

Snapshot setModes(Controller& c, int mode) {
    c.setAllSections(mode);
    wait(c);
    return c.snapshot();
}

// Enderezado y conservado de una partitura con UN tramo: compases [first, last] (desde 1), `kept` BPM.
void checkOneSection(const Score& score, const Heard& heard, double target, long long first, long long last, int kept, bool toEnd,
                     const juce::String& map) {
    Controller c(perfectConfig(heard));
    auto s = prepare(c, score, target);
    if (!s.result) return check(false, "no hay resultado: " + s.error);
    const auto found = tempoSections(s);
    check(found.size() == 1 && found[0].fromBar == first && found[0].toBar - 1 == last && found[0].toEnd == toEnd,
          "un tramo, compases " + juce::String(first) + "-" + juce::String(last) + ": " + describe(s));
    if (found.size() != 1) return;
    check(found[0].bpm == kept && found[0].mode == 0, "propone " + juce::String(kept) + " y empieza en Enderezar (propone " +
                                                          juce::String(found[0].bpm) + ")");
    check(s.bars.empty(), "no propone cortar ni repetir nada (" + juce::String(static_cast<int>(s.bars.size())) + ")");
    const auto straight = expectedTimes(score.beats.size(), [&](std::size_t) { return target; });
    check(s.result->grid.singleTempo() && gridWorst(s.result->grid, straight) < 1e-6, "enderezado: rejilla fija");
    const double a = clickError(*s.result->audio, straight);
    check(a < 1.0, "enderezado: clics a " + juce::String(a, 3) + " ms de la rejilla");

    s = setModes(c, 1);
    if (!s.result) return check(false, "no hay resultado conservando");
    const auto from = static_cast<std::size_t>((first - 1) * 4), to = static_cast<std::size_t>(last * 4);
    const auto wanted = expectedTimes(score.beats.size(), [&](std::size_t i) {
        return i >= from && (i < to || toEnd) ? static_cast<double>(kept) : target;
    });
    check(gridWorst(s.result->grid, wanted) < 1e-6, "conservado: rejilla " + juce::String(target) + " / " + juce::String(kept) + " (" +
                                                        juce::String(gridWorst(s.result->grid, wanted), 4) + " ms)");
    const double b = clickError(*s.result->audio, wanted);
    check(b < 1.0, "conservado: clics a " + juce::String(b, 3) + " ms de la rejilla");
    check(tempoSummary(tempoMarks(s)) == map, "mapa: " + tempoSummary(tempoMarks(s)));
    check(midiDriftMs(tempoMarks(s)) < 1.0, "deriva del MIDI en 10 min: " + juce::String(midiDriftMs(tempoMarks(s)), 3) + " ms");
}

Score ritScore() {
    Score s;
    return s.add(12, 128).add(3, 114).add(12, 128);
}

// Frenazo de 3 compases y vuelta, tambien contando un pulso de mas (13 donde hay 12).
void testTempoRit() {
    const auto score = ritScore();
    const auto map = tx("Compás 1: 130 · Compás 13: 116 · Compás 16: 130");
    std::printf("pulsos exactos\n");
    checkOneSection(score, Heard(score), 130, 13, 15, 116, false, map);
    std::printf("con un pulso contado de mas en el frenazo\n");
    Heard wrong(score); // en el primer compas lento, 5 pulsos en lugar de 4
    const double from = score.beats[48], to = score.beats[52];
    wrong.beats.erase(wrong.beats.begin() + 49, wrong.beats.begin() + 52);
    wrong.down.erase(wrong.down.begin() + 49, wrong.down.begin() + 52);
    for (int k = 4; k >= 1; --k) {
        wrong.beats.insert(wrong.beats.begin() + 49, from + (to - from) * k / 5);
        wrong.down.insert(wrong.down.begin() + 49, false);
    }
    checkOneSection(score, wrong, 130, 13, 15, 116, false, map);
}

// Cambio para siempre: 120 -> 90.
void testTempoChange() {
    Score score;
    score.add(12, 120).add(12, 90);
    checkOneSection(score, Heard(score), 120, 13, 24, 90, true, tx("Compás 1: 120 · Compás 13: 90"));
}

// Acelerando de 3 compases y vuelta; por pasos, un entero por compas.
void testTempoAccel() {
    Score score;
    score.add(10, 100).add(1, 108).add(1, 116).add(1, 124).add(10, 100);
    Controller c(perfectConfig(Heard(score)));
    auto s = prepare(c, score, 100);
    const auto found = tempoSections(s);
    check(found.size() == 1 && found[0].fromBar == 11 && found[0].toBar == 14, "tramo 11-13: " + describe(s));
    if (found.size() != 1) return;
    check(found[0].steps == std::vector<int>({108, 116, 124}), "pasos 108, 116, 124");
    c.setSectionMode(found[0].id, 2);
    wait(c);
    s = c.snapshot();
    if (!s.result) return check(false, "no hay resultado");
    const auto wanted = expectedTimes(score.beats.size(), [](std::size_t i) {
        return i < 40 || i >= 52 ? 100.0 : 108.0 + 8.0 * static_cast<double>((i - 40) / 4);
    });
    check(gridWorst(s.result->grid, wanted) < 1e-6, "rejilla por pasos");
    const double error = clickError(*s.result->audio, wanted);
    check(error < 1.0, "clics a " + juce::String(error, 3) + " ms de la rejilla");

    // Un tempo escrito a mano es entero y escala el tramo.
    c.setSectionBpm(found[0].id, 111);
    wait(c);
    c.setSectionMode(found[0].id, 1);
    wait(c);
    s = c.snapshot();
    check(s.result && std::abs(s.result->grid.bpmAt(42) - 111) < 1e-9, "tempo escrito: 111");
}

// Un compas de 2/4 de verdad.
void testTempoMetre() {
    Score score;
    score.add(10, 120).add(1, 120, 0, 2).add(10, 120);
    Controller c(perfectConfig(Heard(score)));
    auto s = prepare(c, score, 120);
    check(s.sections.size() == 1 && s.sections[0].metre && s.sections[0].beats == 2, "un compas de 2: " + describe(s));
    check(s.recounts.empty(), "no se vuelve a contar");
    if (s.sections.size() != 1 || !s.result) return;
    check(s.result->pieces.empty(), "no se corta nada sin pedirlo");
    s = setModes(c, 1);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result->pieces.empty(), "conservado: tampoco");
    const auto& grid = s.result->grid;
    bool lines = true;
    for (std::size_t i = 0; i < score.beats.size(); ++i)
        lines = lines && (std::abs(grid.barAt(static_cast<double>(i)).start - static_cast<double>(i)) < 1e-6) == score.down[i];
    check(lines, "todos los primeros tiempos en linea de compas");
    check(grid.barAt(40).beats == 2 && grid.barAt(40).number == 11, "el compas 11 es de 2");
    const auto marks = tempoMarks(s);
    check(marks.size() == 3 && marks[1].bar == 11 && marks[1].numerator == 2 && marks[2].bar == 12 && marks[2].numerator == 4,
          "mapa con 2/4 en el compas 11: " + tempoSummary(marks));
    const double error = clickError(*s.result->audio, expectedTimes(score.beats.size(), [](std::size_t) { return 120.0; }));
    check(error < 1.0, "clics a " + juce::String(error, 3) + " ms");
}

// Fallo de conteo puro: un compas contado con 5 pulsos que dura como los demas.
void testTempoSlip() {
    Score score;
    score.add(24, 120);
    Heard wrong(score);
    const double from = score.beats[48], to = score.beats[52];
    wrong.beats.erase(wrong.beats.begin() + 49, wrong.beats.begin() + 52);
    wrong.down.erase(wrong.down.begin() + 49, wrong.down.begin() + 52);
    for (int k = 4; k >= 1; --k) {
        wrong.beats.insert(wrong.beats.begin() + 49, from + (to - from) * k / 5);
        wrong.down.insert(wrong.down.begin() + 49, false);
    }
    Controller c(perfectConfig(wrong));
    const auto s = prepare(c, score, 120);
    if (!s.result) return check(false, "no hay resultado");
    check(s.sections.empty() && s.bars.empty(), "ni tramos ni compases que cortar: " + describe(s));
    check(s.recounts.size() == 1 && s.recounts[0].counted == 5 && s.recounts[0].beats == 4, "se vuelve a contar 5 como 4");
    const auto wanted = expectedTimes(score.beats.size(), [](std::size_t) { return 120.0; });
    const double error = clickError(*s.result->audio, wanted);
    check(error < 1.0, "clics a " + juce::String(error, 3) + " ms");
}

// Un pasaje sin pies ni cabeza (sin primeros tiempos y con pulsos de mas) no corre lo que sigue.
void testTempoDoubt() {
    Score score;
    score.add(32, 120);
    for (int extra : {1, 2, 3}) {
        Heard wrong(score);
        const std::size_t from = 48, to = 64; // compases 13-16
        const double a = score.beats[from], b = score.beats[to];
        const int count = 16 + extra;
        wrong.beats.erase(wrong.beats.begin() + from + 1, wrong.beats.begin() + to);
        wrong.down.erase(wrong.down.begin() + from + 1, wrong.down.begin() + to);
        for (int k = count - 1; k >= 1; --k) {
            const double jitter = 0.06 * std::sin(7.0 * k);
            wrong.beats.insert(wrong.beats.begin() + from + 1, a + (b - a) * (k + jitter) / count);
            wrong.down.insert(wrong.down.begin() + from + 1, false);
        }
        wrong.downs.erase(std::remove_if(wrong.downs.begin(), wrong.downs.end(),
                                         [&](double t) { return t > a + 0.1 && t < b - 0.1; }),
                          wrong.downs.end());
        Controller c(perfectConfig(wrong));
        const auto s = prepare(c, score, 120);
        if (!s.result) return check(false, "no hay resultado");
        double worst = 0;
        for (std::size_t i = to; i < score.beats.size(); i += 4) {
            const double beat = s.result->grid.beat(s.result->mapping.toResult(score.beats[i]));
            worst = std::max(worst, std::abs(beat - s.result->grid.barAt(beat + 0.5).start));
        }
        check(worst < 0.05, juce::String(extra) + " pulsos de mas: despues, primeros tiempos en linea (" + juce::String(worst, 3) +
                                " pulsos; recuentos " + juce::String(static_cast<int>(s.recounts.size())) + ", avisos " +
                                juce::String(static_cast<int>(s.unsure.size())) + ")");
    }
}

// Deriva corriente (+-2 %) y tempo que se va poco a poco: no son tramos.
void testTempoDrift() {
    for (int kind = 0; kind < 3; ++kind) {
        Score score;
        for (int bar = 0; bar < 40; ++bar)
            score.add(1, kind == 0 ? 120 * (1 + 0.02 * std::sin(bar / 5.0))
                         : kind == 1 ? 118 + 4.0 * bar / 40
                                     : 120 * (1 + 0.012 * std::sin(bar * 2.7)));
        Controller c(perfectConfig(Heard(score)));
        const auto s = prepare(c, score, 120);
        check(s.sections.empty() && s.recounts.empty() && s.bars.empty() && s.result && s.result->grid.singleTempo(),
              juce::String(kind == 0 ? "vaiven de 2 %" : kind == 1 ? "de 118 a 122" : "irregular") + ": sin tramos " + describe(s));
    }
}

// MIDI, TXT, acordes, letra, stems, recortes, tramos a mano, guardado y deshacer.
void testTempoMap() {
    const auto score = ritScore();
    const auto song = writeSong("cancion.wav", synth::clickTrack(score.beats, score.duration(), 44100, 2));
    std::vector<double> off; // la pista: la cancion a la mitad y un golpe entre cada dos pulsos
    for (std::size_t i = 0; i + 1 < score.beats.size(); ++i) off.push_back((score.beats[i] + score.beats[i + 1]) / 2);
    auto part = synth::clickTrack(off, score.duration(), 44100, 2);
    const auto whole = synth::clickTrack(score.beats, score.duration(), 44100, 2);
    for (std::size_t ch = 0; ch < part.channels.size(); ++ch)
        for (std::size_t i = 0; i < part.frames(); ++i) part.channels[ch][i] = 0.3f * part.channels[ch][i] + 0.6f * whole.channels[ch][i];
    const auto stem = writeSong("bajo.wav", part);
    auto fake = std::make_shared<FakeControl>();
    fake->result = heardAt("uno dos tres cuatro | cinco seis siete ocho", score.beats[50], 0.54);
    auto setup = lyricsConfig(fake);
    setup.tracker = [score] { return std::make_unique<PerfectTracker>(Heard(score)); };
    Controller c(setup);
    loadAndWait(c, song);
    c.setCountIn(0);
    c.addStems({stem});
    wait(c);
    transcribeAndWait(c);
    auto s = processAndWait(c, 130);
    if (!s.result) return check(false, "no hay resultado");
    const auto straight = s.result->audio;
    const auto stemError = [](const Snapshot& now) { // la pista cae exactamente entre los pulsos del mapa
        const auto audio = pipo::readWav(toPath(now.result->files[1]));
        std::vector<double> wanted;
        for (int i = 4; i < 100; ++i) wanted.push_back(now.result->grid.seconds(i + 0.5));
        return clickError(audio, wanted);
    };
    check(s.result->files.size() == 2, "con pista: " + juce::String(s.result->files.size()) + " " + s.error);
    if (s.result->files.size() < 2) return;
    const double flat = stemError(s);
    check(flat < 2.0, "enderezado: la pista entre los pulsos, a " + juce::String(flat, 3) + " ms");
    s = setModes(c, 1);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result && !s.result->grid.singleTempo() && s.result->audio != straight, "se rehace solo al elegir Conservar");

    const double steady = stemError(s);
    check(steady < 2.0, "conservado: la pista entre los pulsos, a " + juce::String(steady, 3) + " ms");
    check(pipo::readWav(toPath(s.result->files[0])).frames() == pipo::readWav(toPath(s.result->files[1])).frames(),
          "cancion y pista miden lo mismo, muestra a muestra");

    // MIDI leido de vuelta.
    const auto midi = work.getChildFile("mapa.mid");
    check(writeMidi(s, true, midi), "escribe el MIDI");
    juce::MidiFile file;
    juce::FileInputStream stream(midi);
    check(stream.openedOk() && file.readFrom(stream), "se lee");
    const int ppq = file.getTimeFormat();
    std::vector<std::pair<double, double>> tempos; // (pulso, bpm)
    int signatures = 0;
    for (int t = 0; t < file.getNumTracks(); ++t)
        for (const auto* e : *file.getTrack(t)) {
            if (e->message.isTempoMetaEvent())
                tempos.push_back({e->message.getTimeStamp() / ppq, 60.0 / e->message.getTempoSecondsPerQuarterNote()});
            signatures += e->message.isTimeSignatureMetaEvent();
        }
    check(tempos.size() == 3 && tempos[0].first == 0 && tempos[1].first == 48 && tempos[2].first == 60 &&
              std::abs(tempos[0].second - 130) < 1e-3 && std::abs(tempos[1].second - 116) < 1e-3 &&
              std::abs(tempos[2].second - 130) < 1e-3 && signatures == 1,
          "tempos en los pulsos 0, 48 y 60; un compas");
    check(tempoMapText(s).contains(tx("Compás   13")) && tempoMapText(s).contains("116"), "tabla de texto");

    // Exportar deja el mapa al lado.
    const auto folder = work.getChildFile("salida");
    folder.createDirectory();
    c.exportTo(folder);
    wait(c);
    check(folder.findChildFiles(juce::File::findFiles, false, "*mapa de tempo*.mid").size() == 1 &&
              folder.findChildFiles(juce::File::findFiles, false, "*mapa de tempo*.txt").size() == 1,
          "exportar escribe el mapa (.mid y .txt)");

    // Letra y escucha A/B: cada pulso del original cae donde dice el mapa.
    const auto wanted = expectedTimes(score.beats.size(), [](std::size_t i) { return i >= 48 && i < 60 ? 116.0 : 130.0; });
    double worst = 0, back = 0;
    for (std::size_t i = 4; i + 4 < score.beats.size(); ++i) {
        worst = std::max(worst, std::abs(s.result->mapping.toResult(score.beats[i]) - wanted[i]) * 1000);
        back = std::max(back, std::abs(s.result->mapping.toSource(wanted[i]) - score.beats[i]) * 1000);
    }
    check(worst < 1.0 && back < 1.0, "A/B: " + juce::String(worst, 3) + " y " + juce::String(back, 3) + " ms");
    const auto words = viewLyrics(c.snapshot(), true);
    check(words.size() == 2 && std::abs(words[0].start - wanted[50]) < 0.002, "la letra sigue el mapa");
    const auto before = viewChords(s, false), after = viewChords(s, true);
    bool chords = !after.empty();
    for (const auto& chord : after) {
        if (chord.start < 0.01) continue;
        chords = chords && std::any_of(before.begin(), before.end(), [&](const pipo::Chord& was) {
                     return std::abs(s.result->mapping.toBaseSeconds(was.start) - chord.start) < 0.02;
                 });
    }
    check(chords, "los acordes siguen el mapa");

    // Recorte que cruza el cambio de tempo: compases 12 y 13 (uno a 130 y otro a 116).
    const double length = s.result->audio->duration(), removed = s.result->grid.span(44, 8);
    check(c.addClip({ClipOp::Type::remove, 44, 52}), "borrar dos compases a caballo del cambio");
    wait(c);
    s = c.snapshot();
    if (!s.result) return check(false, "no hay resultado");
    check(std::abs(removed - (4 * 60.0 / 130 + 4 * 60.0 / 116)) < 1e-9 && std::abs(s.result->audio->duration() - (length - removed)) < 0.001,
          "dura lo que esos compases menos");
    std::vector<double> rest;
    for (std::size_t i = 0; i + 8 < score.beats.size(); ++i)
        rest.push_back(i < 44 ? wanted[i] : wanted[i + 8] - removed);
    check(gridWorst(s.result->grid, rest) < 1e-6, "el mapa pierde esos pulsos");
    const double error = clickError(*s.result->audio, rest, 0.0, rest[rest.size() - 2]);
    check(error < 1.0, "clics a " + juce::String(error, 3) + " ms");
    c.undo();
    wait(c);

    // Guardar, abrir, deshacer.
    const auto state = c.saveState();
    {
        Controller other(setup);
        other.restoreState(state);
        wait(other);
        const auto restored = tempoSections(other.snapshot());
        check(restored.size() == 1 && restored[0].mode == 1, "se guarda Conservar");
        auto xml = juce::parseXML(state);
        xml->deleteAllChildElementsWithTagName("section");
        xml->removeAttribute("countBars");
        Controller old(setup);
        old.restoreState(xml->toString());
        wait(old);
        const auto plain = old.snapshot();
        check(tempoSections(plain).size() == 1 && tempoSections(plain)[0].mode == 0 && plain.grid.time.singleTempo() &&
                  plain.settings.countBars == 0,
              "estado anterior: todo Enderezar y sin cuenta");
        xml->setAttribute("countIn", true);
        Controller counted(setup);
        counted.restoreState(xml->toString());
        wait(counted);
        check(counted.snapshot().settings.countBars == 1, "estado anterior con cuenta: un compas");
    }
    s = c.snapshot();
    const double id = tempoSections(s).front().id;
    c.setSectionMode(id, 0);
    c.undo();
    wait(c);
    check(tempoSections(c.snapshot())[0].mode == 1, "deshacer");
    c.redo();
    wait(c);
    check(tempoSections(c.snapshot())[0].mode == 0, "rehacer");

    // Mover, quitar y anadir.
    c.moveSection(id, 13, 17);
    wait(c);
    auto found = tempoSections(c.snapshot());
    check(found.size() == 1 && found[0].fromBar == 13 && found[0].toBar == 17, "mover limites: " + describe(c.snapshot()));
    c.removeSection(id);
    wait(c);
    check(tempoSections(c.snapshot()).empty() && c.snapshot().grid.time.singleTempo(), "quitar");
    c.addSection(5, 9);
    wait(c);
    found = tempoSections(c.snapshot());
    check(found.size() == 1 && found[0].added && found[0].fromBar == 5 && found[0].toBar == 9 && found[0].mode == 1,
          "anadir por compases: " + describe(c.snapshot()));
    if (found.size() == 1) {
        c.setSectionBpm(found[0].id, 100);
        wait(c);
        check(std::abs(c.snapshot().grid.time.bpmAt(18) - 100) < 1e-9, "a 100");
        c.removeSection(found[0].id);
        wait(c);
        check(tempoSections(c.snapshot()).empty(), "y se quita");
    }
}

// Cuenta de entrada en 4/4, 3/4 y 6/8.
void testTempoCount() {
    for (const auto& [size, metre, name] : {std::tuple{4, pipo::Metre::fourFour, "4/4"}, std::tuple{3, pipo::Metre::threeFour, "3/4"},
                                             std::tuple{2, pipo::Metre::sixEight, "6/8"}}) {
        Score score;
        score.add(16, 100, 0, size);
        Controller c(perfectConfig(Heard(score)));
        loadAndWait(c, scoreSong(score));
        c.setMetre(static_cast<int>(metre));
        wait(c);
        check(c.snapshot().settings.countBars == 2, "cancion nueva: 2 compases");
        for (int bars : {2, 1, 0}) {
            c.setCountIn(bars);
            const auto s = processAndWait(c, 100);
            if (!s.result) return check(false, "no hay resultado: " + s.error);
            const int beats = bars * s.result->plan.beatsPerBar;
            const double first = firstSound(*s.result->audio);
            check(s.result->plan.beatsPerBar == size && s.result->countBeats == beats && std::abs(first - beats * 0.6) < 0.005,
                  juce::String(name) + ", " + juce::String(bars) + " compases: " + juce::String(s.result->countBeats) +
                      " pulsos, suena a " + juce::String(first, 4) + " s");
        }
    }
    // Anacrusa: los pulsos sueltos quedan antes del 1, dentro de la cuenta.
    Score score;
    score.add(16, 100);
    Heard pickup(score);
    for (std::size_t i = 0; i < pickup.down.size(); ++i) pickup.down[i] = i % 4 == 1;
    pickup.downs.clear();
    for (std::size_t i = 1; i < score.beats.size(); i += 4) pickup.downs.push_back(score.beats[i]);
    Controller c(perfectConfig(pickup));
    loadAndWait(c, scoreSong(score));
    const auto s = processAndWait(c, 100);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result->countBeats == 8 && std::abs(firstSound(*s.result->audio) - 7 * 0.6) < 0.005,
          "con anacrusa de 1: entra un pulso antes del compas 3 (" + juce::String(firstSound(*s.result->audio), 4) + " s)");
}

// Con la red de verdad: solo se informa del error.
void testTempoNetwork() {
    if (!hasModel()) return;
    Score gradual;
    gradual.add(12, 128).add(1, 128, 116).add(1, 114).add(1, 116, 128).add(12, 128);
    for (const auto& [score, kind] : {std::pair{ritScore(), "de golpe"}, std::pair{gradual, "poco a poco"}}) {
    std::vector<int> position;
    for (std::size_t i = 0; i < score.beats.size(); ++i) position.push_back(static_cast<int>(i % 4));
    Controller c(config());
    loadAndWait(c, writeSong("banda.wav", synth::bars(score.beats, position, score.duration(), 44100, 11)));
    c.setCountIn(0);
    auto s = processAndWait(c, 130);
    for (int mode : {0, 1}) {
        if (mode == 1) s = setModes(c, 1);
        if (!s.result) return check(false, "no hay resultado");
        if (mode == 0 && std::getenv("PIPO_DETALLE")) {
            const auto& a = s.beats->analysis;
            for (const auto& b : a.tracking.beats)
                if (b.time > score.beats[44] && b.time < score.beats[68]) {
                    std::size_t k = 0;
                    for (std::size_t j = 0; j < score.beats.size(); ++j)
                        if (std::abs(score.beats[j] - b.time) < std::abs(score.beats[k] - b.time)) k = j;
                    std::printf("    pulso %.3f (verdad %zu %+.0f ms) ev %.2f d %.2f\n", b.time, k, (b.time - score.beats[k]) * 1000, b.evidence, b.downbeat);
                }
            for (const auto& r : s.recounts) std::printf("    recuento %.2f-%.2f %d->%d\n", r.from, r.to, r.counted, r.beats);
            std::printf("    verdad 48 %.3f, 60 %.3f\n", score.beats[48], score.beats[60]);
        }
        std::vector<double> errors;
        for (std::size_t i = 4; i + 4 < score.beats.size(); ++i) {
            const double at = s.result->mapping.toResult(score.beats[i]);
            const double beat = s.result->grid.beat(at);
            errors.push_back(std::abs(at - s.result->grid.seconds(std::round(beat))) * 1000);
        }
        std::sort(errors.begin(), errors.end());
        std::printf("RESULTADO red %s, frenazo %s: tramos %s mediana=%.2f ms max=%.2f ms\n", mode ? "conservado" : "enderezado", kind,
                    describe(s).toRawUTF8(), errors[errors.size() / 2], errors.back());
        check(errors[errors.size() / 2] < 10, "con la red, mediana < 10 ms");
    }
    }
}

void allCombos(juce::Component& root, std::vector<juce::ComboBox*>& out) {
    for (auto* child : root.getChildren()) {
        if (auto* box = dynamic_cast<juce::ComboBox*>(child)) out.push_back(box);
        allCombos(*child, out);
    }
}

// El texto que se ve en los desplegables, no solo el valor guardado.
void testGridCombo() {
    Score score;
    score.add(16, 100);
    const auto song = scoreSong(score);
    const auto text = [](PluginEditor& editor, const juce::String& title) {
        std::vector<juce::ComboBox*> boxes;
        allCombos(editor, boxes);
        for (auto* box : boxes)
            if (box->getTitle() == title) return box->getText();
        return juce::String("(no existe)");
    };
    const auto filled = [](PluginEditor& editor, const juce::String& when) {
        std::vector<juce::ComboBox*> boxes;
        allCombos(editor, boxes);
        juce::StringArray empty;
        for (auto* box : boxes)
            if (box->getText().isEmpty()) empty.add(box->getTitle());
        check(boxes.size() >= 4 && empty.isEmpty(),
              when + ": " + juce::String(static_cast<int>(boxes.size())) + " desplegables, vacios: " + empty.joinIntoString(", "));
    };
    PluginProcessor p(perfectConfig(Heard(score)));
    auto& c = p.controller();
    juce::String state;
    {
        std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
        editor->setGridKind(GridKind::quarter);
        editor->refresh();
        check(text(*editor, "Rejilla") == "Rejilla: negra", "sin cancion: " + text(*editor, "Rejilla"));
        filled(*editor, "sin cancion");
        loadAndWait(c, song);
        editor->refresh();
        check(text(*editor, "Rejilla") == "Rejilla: negra", "al cargar: " + text(*editor, "Rejilla"));
        filled(*editor, "cancion cargada");
        editor->setGridKind(GridKind::eighth);
        for (const auto& [metre, name] : {std::pair{pipo::Metre::threeFour, "Rejilla: corchea"}, std::pair{pipo::Metre::twoFour, "Rejilla: corchea"},
                                          std::pair{pipo::Metre::sixEight, "Rejilla: corchea"}, std::pair{pipo::Metre::fourFour, "Rejilla: corchea"}}) {
            c.setMetre(static_cast<int>(metre));
            wait(c);
            editor->refresh();
            editor->refresh();
            check(text(*editor, "Rejilla") == name, pipo::metreName(metre) + juce::String(": ") + text(*editor, "Rejilla"));
            filled(*editor, pipo::metreName(metre));
        }
        editor->setGridKind(GridKind::quarter);
        c.setMetre(static_cast<int>(pipo::Metre::sixEight));
        wait(c);
        editor->refresh();
        check(text(*editor, "Rejilla") == tx("Rejilla: negra con puntillo"), "6/8 en dos: " + text(*editor, "Rejilla"));
        editor->setGridKind(GridKind::triplet); // en dos no hay tresillo: queda la corchea
        editor->refresh();
        check(text(*editor, "Rejilla") == "Rejilla: corchea", "6/8 sin tresillo: " + text(*editor, "Rejilla"));
        c.setMetre(static_cast<int>(pipo::Metre::threeFour));
        wait(c);
        editor->refresh();
        check(text(*editor, "Rejilla") == "Rejilla: tresillo de corcheas", "3/4: " + text(*editor, "Rejilla"));
        editor->setGridKind(GridKind::sixteenth);
        processAndWait(c, 100);
        editor->refresh();
        filled(*editor, "procesada");
        state = c.saveState();
    }
    {
        std::unique_ptr<PluginEditor> again(static_cast<PluginEditor*>(p.createEditor()));
        again->refresh();
        check(text(*again, "Rejilla") == "Rejilla: semicorchea", "al reabrir la ventana: " + text(*again, "Rejilla"));
        filled(*again, "reabierta");
    }
    PluginProcessor other(perfectConfig(Heard(score)));
    other.controller().restoreState(state);
    wait(other.controller());
    std::unique_ptr<PluginEditor> restored(static_cast<PluginEditor*>(other.createEditor()));
    restored->refresh();
    check(text(*restored, "Rejilla") == "Rejilla: semicorchea", "al restaurar el proyecto: " + text(*restored, "Rejilla"));
    filled(*restored, "restaurada");
}
