// Pruebas de compases completos, cuenta de entrada, estados antiguos, avisos, acordes y exportacion.

// Banda sintetica a 120 BPM con un compas de `odd` pulsos en el compas 9 (0: ninguno).
struct BarSong {
    std::vector<double> beats;
    std::vector<int> position;
    juce::File file;
};

BarSong barSong(const juce::String& name, int odd, double from = 0.5, double duration = 44, int second = -1) {
    BarSong s;
    s.beats = synth::beatTimes({}, from, duration);
    for (int bar = 0; s.position.size() < s.beats.size(); ++bar)
        for (int i = 0; i < (odd > 0 && (bar == 9 || bar == second) ? odd : 4); ++i) s.position.push_back(i);
    s.position.resize(s.beats.size());
    s.file = writeSong(name, synth::bars(s.beats, s.position, duration, 44100, 11));
    return s;
}

int pending(const Snapshot& s) {
    int n = 0;
    for (const auto& e : s.bars) n += !e.chosen && e.action == 0 && e.recommended != 0;
    return n;
}

void testBarsApp() {
    if (!hasModel()) return;
    const auto song = barSong("compas.wav", 2);
    const auto stem = work.getChildFile("pista.wav");
    song.file.copyFileTo(stem);
    Controller c(config());
    loadAndWait(c, song.file);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    c.addStems({stem});
    wait(c);
    const double bpm = Controller::suggestedBpm(*c.snapshot().analysis);
    auto s = c.snapshot();
    check(s.bars.size() == 1 && s.bars[0].issue.beats == 2 && s.bars[0].recommended != 0, "encuentra el compas de 2");
    if (s.bars.size() != 1) return;
    const double id = s.bars[0].id, time = s.bars[0].issue.time;
    const int recommended = s.bars[0].recommended;
    // Seguridad: nada toca el audio sin aceptarlo.
    check(s.bars[0].action == 0 && pending(s) == 1 && !visibleDoubts(s).empty(), "es solo una propuesta, con su aviso");
    s = processAndWait(c, bpm);
    if (!s.result) return check(false, "no hay resultado");
    check(s.result->pieces.empty(), "al procesar no se corta ni se repite nada");
    const auto plain = s.result->audio;
    const double period = 60.0 / bpm, bar = 4 * period;

    // Primeros tiempos despues del empalme. La red puede situar el compas raro unos compases
    // tarde, asi que se mide desde donde ella lo coloca.
    const auto onLines = [&](const Snapshot& snapshot) {
        const auto& m = snapshot.result->mapping;
        double worst = 0;
        for (std::size_t i = 0; i < song.beats.size(); ++i) {
            if (song.position[i] != 0 || song.beats[i] < time + 5) continue;
            const double base = (m.map.beatAt(song.beats[i]) - m.firstBeat + m.leadBeats) * period;
            const double t = m.timeline.toEdited(base);
            worst = std::max(worst, std::abs(t - std::round(t / bar) * bar));
        }
        return worst;
    };
    check(onLines(s) > 0.3, "sin aceptar, la linea de compas sigue descuadrada");

    c.setBarAction(id, recommended);
    wait(c);
    s = c.snapshot();
    check(s.result && !s.result->pieces.empty() && visibleDoubts(s).empty(), "aceptada: hay empalmes y no queda aviso");
    if (!s.result) return;
    const double total = onLines(s);
    check(total < 0.02, "con el compas completado, primeros tiempos en linea (" + juce::String(total * 1000, 2) + " ms)");
    // De donde sale ese error: de donde situa la red los pulsos, del mapa que los suaviza o del empalme.
    {
        const auto& m = s.result->mapping;
        const auto& detected = s.analysis->analysis.tracking.beats;
        double network = 0, smoothing = 0, splice = 0;
        for (std::size_t i = 0; i < song.beats.size(); ++i) {
            if (song.position[i] != 0 || song.beats[i] < time + 5) continue;
            std::size_t k = 0;
            for (std::size_t j = 1; j < detected.size(); ++j)
                if (std::abs(detected[j].time - song.beats[i]) < std::abs(detected[k].time - song.beats[i])) k = j;
            const double index = std::round(m.map.beatAt(detected[k].time));
            const double grid = m.timeline.toEdited((index - m.firstBeat + m.leadBeats) * period);
            network = std::max(network, std::abs(detected[k].time - song.beats[i]));
            smoothing = std::max(smoothing, std::abs(m.map.timeAt(index) - detected[k].time));
            splice = std::max(splice, std::abs(grid - std::round(grid / bar) * bar));
        }
        std::printf("  peor caso: red %.2f ms, mapa %.2f ms, empalme %.4f ms\n", network * 1000, smoothing * 1000, splice * 1000);
        check(splice < 0.001, "el empalme aporta menos de 1 ms");
        // Y en el audio: despues del empalme son las mismas muestras, desplazadas un numero entero de pulsos.
        const auto& last = s.result->pieces.back();
        const auto from = static_cast<std::size_t>(std::llround(last.from * period * plain->sampleRate));
        const auto count = std::min(plain->frames() - from, static_cast<std::size_t>(plain->sampleRate));
        const auto at = s.result->audio->frames() - (plain->frames() - from);
        bool same = true;
        for (std::size_t i = 0; i < count; ++i)
            same = same && std::abs(s.result->audio->channels[0][at + i] - plain->channels[0][from + i]) < 1e-6f;
        check(same, "el audio posterior queda desplazado sin error de muestras");
    }
    const auto a = pipo::readWav(toPath(s.result->files[0])), b = pipo::readWav(toPath(s.result->files[1]));
    check(sameAudio(a, b), "la pista lleva exactamente los mismos empalmes");
    const auto frames = a.frames();

    c.setBarAction(id, 3 - recommended);
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->audio->frames() != frames && onLines(s) < 0.02, "la otra opcion tambien cuadra");
    c.setBarAction(id, 0);
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->pieces.empty() && s.bars[0].chosen && !visibleDoubts(s).empty(), "Dejar igual: no se toca");
    c.undo();
    c.undo();
    wait(c);
    check(c.snapshot().bars[0].action == recommended, "deshacer");

    const auto state = c.saveState();
    c.setCompleteBars(false);
    wait(c);
    check(c.snapshot().bars.empty() && c.snapshot().result && c.snapshot().result->pieces.empty(), "se puede apagar");
    {
        Controller other(config());
        other.restoreState(state);
        wait(other);
        check(other.snapshot().bars.size() == 1 && other.snapshot().bars[0].action == recommended, "lo aceptado se guarda");
        // Un proyecto de la version anterior no vuelve a cortar nada.
        const auto old = state.replace("version=\"3\"", "version=\"2\"");
        Controller previous(config());
        previous.restoreState(old);
        wait(previous);
        const auto restored = previous.snapshot();
        check(restored.bars.size() == 1 && restored.bars[0].action == 0 && !restored.bars[0].chosen &&
                  restored.settings.completeBars,
              "estado de la version anterior: los cortes quedan como propuestas");
    }

    // Mover una propuesta a otro compas: sigue pendiente hasta aceptarla.
    c.setCompleteBars(true);
    c.undo();
    c.undo();
    c.undo();
    c.resetBeats();
    c.setBarAction(id, 0);
    wait(c);
    const int start = c.snapshot().bars[0].issue.start;
    c.moveBarFix(id, start - 8);
    s = c.snapshot();
    check(s.bars.size() == 1 && s.bars[0].issue.start == start - 8, "la propuesta se lleva a otro sitio");
    c.setBarAction(id, recommended);
    wait(c);
    s = c.snapshot();
    const double moved = (start - 8 - s.grid.firstBeat + s.grid.leadBeats) * period;
    check(s.result && s.result->pieces.size() >= 2 && std::abs(s.result->pieces[0].length * period - moved) < bar,
          "y se aplica ahi");

    // Avisos: "Esta bien" se deshace y se guarda.
    c.setBarAction(id, 0);
    wait(c);
    const auto doubts = visibleDoubts(c.snapshot());
    if (doubts.empty()) return check(false, "no hay avisos");
    const auto* audio = c.snapshot().result->audio.get();
    c.dismissDoubt(doubts[0].from, doubts[0].to);
    wait(c);
    check(visibleDoubts(c.snapshot()).size() + 1 == doubts.size() && c.snapshot().result->audio.get() == audio,
          "Esta bien: quita el aviso sin volver a procesar");
    Controller third(config());
    third.restoreState(c.saveState());
    wait(third);
    check(visibleDoubts(third.snapshot()).size() + 1 == doubts.size(), "el aviso descartado se guarda");
    c.undo();
    check(visibleDoubts(c.snapshot()).size() == doubts.size(), "y se deshace");
}

// Agrandar y Recortar en cualquier pulso, y "Aceptar todas".
void testBarManual() {
    {
        const auto song = barSong("seguida.wav", 0);
        Controller c(classicConfig());
        loadAndWait(c, song.file);
        c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
        auto s = processAndWait(c, 120);
        if (!s.result) return check(false, "no hay resultado");
        const auto frames = static_cast<long long>(s.result->audio->frames());
        const auto grown = [&] {
            wait(c);
            const auto now = c.snapshot();
            return now.result ? (static_cast<long long>(now.result->audio->frames()) - frames) / 22050.0 : -999.0;
        };
        c.addBarFix(40, 2, 3);
        check(c.snapshot().bars.size() == 1 && c.snapshot().bars[0].manual && std::abs(grown() - 3) < 0.01,
              "Agrandar en un pulso elegido: 3 tiempos mas");
        c.addBarFix(20, 1, 2);
        check(c.snapshot().bars.size() == 2 && std::abs(grown() - 1) < 0.01, "Recortar en otro: 2 menos");
        const auto state = c.saveState();
        const double first = c.snapshot().bars[0].id;
        c.moveBarFix(first, 24);
        check(c.snapshot().bars[0].issue.start == 24 && std::abs(grown() - 1) < 0.01, "se puede mover");
        c.setBarAction(first, 0);
        check(c.snapshot().bars.size() == 1 && std::abs(grown() - 3) < 0.01, "Quitar");
        c.undo();
        check(c.snapshot().bars.size() == 2, "y deshacer");
        Controller other(classicConfig());
        other.restoreState(state);
        wait(other);
        check(other.snapshot().bars.size() == 2 && other.snapshot().bars[0].manual, "los cambios propios se guardan");
    }
    if (!hasModel()) return;
    const auto song = barSong("dos.wav", 2, 0.5, 70, 22);
    Controller c(config());
    loadAndWait(c, song.file);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    auto s = processAndWait(c, Controller::suggestedBpm(*c.snapshot().analysis));
    const int proposals = pending(s);
    check(proposals >= 2 && s.result && s.result->pieces.empty(), juce::String(proposals) + " propuestas, ninguna aplicada");
    c.acceptAllBars();
    wait(c);
    s = c.snapshot();
    check(pending(s) == 0 && s.result && s.result->pieces.size() >= 3, "Aceptar todas");
    c.undo();
    wait(c);
    s = c.snapshot();
    check(pending(s) == proposals && s.result && s.result->pieces.empty(), "se deshace de una vez");
}

// Primer sample audible, en segundos.
double firstSound(const pipo::AudioBuffer& a, float threshold = 0.02f) {
    for (std::size_t i = 0; i < a.frames(); ++i)
        if (std::abs(a.channels[0][i]) > threshold) return static_cast<double>(i) / a.sampleRate;
    return 1e9;
}

void testCountIn() {
    const auto beats = synth::beatTimes({}, 2.0, 30);
    const auto song = writeSong("silencio_delante.wav", synth::clickTrack(beats, 30, 44100, 2));
    Controller c(classicConfig());
    loadAndWait(c, song);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    auto s = processAndWait(c, 120);
    if (!s.result) return check(false, "no hay resultado");
    check(firstSound(*s.result->audio) < 0.05, "sin cuenta, el primer pulso al principio");
    c.setCountIn(true);
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->countBeats == 4 && std::abs(firstSound(*s.result->audio) - 2.0) < 0.005,
          "un compas de silencio delante (" + juce::String(firstSound(*s.result->audio), 4) + " s)");
    auto file = pipo::readWav(toPath(s.result->files[0]));
    check(firstSound(file) > 1.9, "los clics no van al archivo si no se pide");
    c.setCountClicks(true);
    wait(c);
    s = c.snapshot();
    file = pipo::readWav(toPath(s.result->files[0]));
    check(firstSound(file) < 0.01 && firstSound(*s.result->audio) > 1.9, "con la opcion, clics en el archivo");

    // Con anacrusa: el compas que ya hay delante del tiempo 1 sirve de cuenta.
    c.setCountClicks(false);
    c.setCountIn(false);
    c.shiftDownbeat(1);
    s = processAndWait(c, 120);
    if (!s.result) return check(false, "no hay resultado");
    const auto length = s.result->audio->frames();
    check(s.result->plan.leadBeats > 0, "anacrusa de " + juce::String(s.result->plan.leadBeats));
    c.setCountIn(true);
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->audio->frames() == length && s.result->countBeats == 4 &&
              std::abs(s.result->audio->duration() - length / 44100.0) < 1e-9,
          "con anacrusa no se anade otro compas");
}

// Un estado de la version anterior se abre igual que antes.
void testOldState() {
    const auto song = writeSong("cancion.wav", music());
    juce::XmlElement xml("pipoTempoIA");
    xml.setAttribute("version", 1);
    xml.setAttribute("song", song.getFullPathName());
    xml.setAttribute("targetBpm", 112.25);
    xml.setAttribute("beatsPerBar", 3);
    Controller c(config());
    c.restoreState(xml.toString());
    wait(c);
    const auto s = c.snapshot();
    check(s.analysis && s.settings.targetBpm == 112.25 && s.grid.beatsPerBar == 3, "abre cancion y ajustes");
    check(!s.settings.completeBars && s.settings.countBars == 0 && s.settings.metre == 0 && s.bars.empty(),
          "sin completar compases ni cuenta");
    check(c.saveState().contains("version=\"3\""), "al guardar pasa a la version 3");
}

void testHarmonyApp() {
    const auto song = barSong("acordes.wav", 0);
    Controller c(config());
    c.loadSong(song.file);
    wait(c);
    auto s = c.snapshot();
    check(s.harmony && s.chords && !s.harmonyBusy && !s.chords->empty(), "hay tono y acordes");
    if (!s.chords) return;
    const auto times = s.beats->analysis.map.beatTimes();
    bool onBeats = true;
    for (const auto& chord : *s.chords)
        if (chord.start > 0.01) {
            double nearest = 1e9;
            for (double t : times) nearest = std::min(nearest, std::abs(t - chord.start));
            onBeats = onBeats && nearest < 1e-6;
        }
    check(onBeats, "los cambios caen en pulsos");
    s = processAndWait(c, 100);
    const auto shown = viewChords(s, true);
    check(!shown.empty() && shown.back().end <= s.result->audio->duration() + 1e-6, "acordes en el tiempo del resultado");
    c.setDisplayShift(2, 1);
    check(c.snapshot().result != nullptr && c.snapshot().transpose == 2 && c.snapshot().capo == 1,
          "transporte y cejilla solo cambian lo que se ve");

    const auto midiFile = work.getChildFile("acordes.mid");
    check(writeMidi(c.snapshot(), true, midiFile), "escribe MIDI");
    juce::FileInputStream stream(midiFile);
    juce::MidiFile midi;
    check(midi.readFrom(stream) && midi.getNumTracks() == 1, "MIDI legible");
    int markers = 0;
    double tempo = 0;
    int numerator = 0, denominator = 0;
    for (const auto* e : *midi.getTrack(0)) {
        if (e->message.isTextMetaEvent()) ++markers;
        if (e->message.isTempoMetaEvent()) tempo = 60.0 / e->message.getTempoSecondsPerQuarterNote();
        if (e->message.isTimeSignatureMetaEvent()) e->message.getTimeSignatureInfo(numerator, denominator);
    }
    check(markers > 0 && std::abs(tempo - 100) < 0.01 && numerator == 4 && denominator == 4,
          "tempo, compas y marcadores de acordes");
    const auto sheet = chordSheet(c.snapshot(), true);
    check(sheet.contains(tx("Compás: 4/4")) && sheet.contains("   1 |") && sheet.contains("Tono:"), "hoja por compases");

    // 6/8: el pulso es la negra con puntillo y el DAW cuenta en negras.
    c.setMetre(static_cast<int>(pipo::Metre::sixEight));
    wait(c);
    s = c.snapshot();
    check(s.grid.beatsPerBar == 2 && s.metre.quartersPerBeat == 1.5 && std::abs(dawBpm(s, 100) - 150) < 1e-9,
          "6/8: dos pulsos; 100 negras con puntillo son 150 negras");
    check(writeMidi(s, true, midiFile), "escribe MIDI en 6/8");
    c.setMetre(0);
    check(c.snapshot().grid.beatsPerBar == 4, "vuelve a automatico");
}
