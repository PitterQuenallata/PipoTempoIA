// Simplificacion: correccion por compases, "Revisar", Escuchar, tempo fijo o respetar y disposicion.

// Los "1" de la rejilla actual, en segundos del original.
std::vector<double> linesOf(const Controller& c) {
    std::vector<double> out;
    for (const auto& l : c.snapshot().barLines) out.push_back(l.time);
    return out;
}

int lineAt(const std::vector<double>& lines, double time) {
    int best = 0;
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (std::abs(lines[i] - time) < std::abs(lines[static_cast<std::size_t>(best)] - time)) best = static_cast<int>(i);
    return best;
}

bool near(double a, double b, double tolerance = 0.001) { return std::abs(a - b) <= tolerance; }

// Cuantos pulsos de `a` (instantes) han dejado de estar en `b`, y entre que instantes.
struct Changed {
    int count = 0;
    double from = 1e9, to = -1e9;
};
Changed changedBeats(const std::vector<double>& a, const std::vector<double>& b) {
    Changed out;
    for (double t : a)
        if (std::none_of(b.begin(), b.end(), [t](double u) { return std::abs(u - t) < 1e-9; }))
            ++out.count, out.from = std::min(out.from, t), out.to = std::max(out.to, t);
    return out;
}

Score steady(int bars = 16, double bpm = 100) {
    Score s;
    s.add(bars, bpm);
    return s;
}

void testBarDrag() {
    const auto score = steady();
    const auto song = scoreSong(score);
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, song);
    processAndWait(c, 100);
    const auto before = linesOf(c);
    const auto beats = timesOf(c);
    check(before.size() >= 16 && near(before[5], score.downs[5]), "hay una linea por compas");
    check(!c.snapshot().canUndo || c.snapshot().undoName.isNotEmpty(), "lo que se deshace tiene nombre");

    const double line = before[5], to = line + 0.21;
    check(c.moveBar(line, to), "mover el 1 del compas 6");
    wait(c);
    auto s = c.snapshot();
    const auto after = linesOf(c);
    const int j = lineAt(after, to);
    check(near(after[static_cast<std::size_t>(j)], to), "el 1 cae donde se solto (" +
          juce::String((after[static_cast<std::size_t>(j)] - to) * 1000, 4) + " ms)");
    bool rest = after.size() == before.size();
    for (std::size_t i = 0; rest && i < after.size(); ++i)
        if (static_cast<int>(i) != j) rest = near(after[i], before[i], 1e-9);
    check(rest, "los demas compases no se mueven");
    const auto moved = changedBeats(beats, timesOf(c));
    check(moved.count == 7 && moved.from > before[4] && moved.to < before[6],
          "solo cambian los pulsos de los dos compases vecinos (" + juce::String(moved.count) + ")");
    check(near(timesOf(c)[21] - timesOf(c)[20], timesOf(c)[23] - timesOf(c)[22], 1e-9), "repartidos por igual");
    int pinned = 0;
    for (const auto& l : s.barLines) pinned += l.pinned;
    check(pinned == 1 && s.barLines[static_cast<std::size_t>(j)].pinned, "una sola chincheta: la que se movio");
    check(s.undoName == tx("mover el 1") && !s.result, "nombre al deshacer: " + s.undoName);

    s = processAndWait(c, 100);
    if (!s.result) return check(false, "no hay resultado");
    const double beat = s.beats->analysis.map.beatAt(to) - s.grid.firstBeat + s.grid.leadBeats;
    const double expected = s.grid.time.seconds(std::round(beat)) + s.result->countBeats * 0.6;
    check(near(s.result->mapping.toResult(to), expected),
          "en el resultado el 1 cae en su sitio (" + juce::String((s.result->mapping.toResult(to) - expected) * 1000, 3) + " ms)");

    // Volver a mover lo mismo no apila chinchetas.
    check(c.moveBar(after[static_cast<std::size_t>(j)], line + 0.1), "mover otra vez");
    check(c.snapshot().beatEdits.bars.size() == 1, "sigue siendo una sola correccion");
    const auto [low, high] = c.barLimits(line + 0.1);
    check(low > before[4] && high < before[6] && c.moveBar(line + 0.1, before[9]) && near(linesOf(c)[static_cast<std::size_t>(j)], high),
          "no puede saltar mas alla del compas vecino");

    check(c.releaseBar(linesOf(c)[static_cast<std::size_t>(j)]), "Soltar");
    wait(c);
    bool restored = linesOf(c).size() == before.size() && timesOf(c) == beats;
    check(restored && c.snapshot().beatEdits.empty(), "al soltar vuelve exactamente a como estaba");
    check(c.snapshot().undoName == tx("soltar un compás"), "nombre: " + c.snapshot().undoName);
    c.undo();
    wait(c);
    check(c.snapshot().redoName == tx("soltar un compás") && !c.snapshot().beatEdits.empty(), "deshacer el soltar");

    // Iman: el golpe fuerte antes que el ruido mas cercano; sin golpes fuertes, el mas cercano.
    const std::vector<double> onsets{1.000, 1.060, 1.500};
    const std::vector<float> strength{1.0f, 0.3f, 0.9f};
    check(magnetTime(onsets, strength, 1.05, 0.1) == 1.000, "iman: prefiere el golpe fuerte");
    check(magnetTime(onsets, strength, 1.30, 0.1) == 1.30, "iman: sin nada cerca, donde se suelta");
    check(near(c.magnetBar(score.downs[3] + 0.04, 0.1), score.downs[3], 0.005), "iman sobre la cancion");
    check(!c.strongHits(score.downs[3] - 0.1, score.downs[3] + 0.1).empty(), "golpes fuertes para iluminar");

    // El estado guarda las correcciones.
    const auto state = c.saveState();
    check(state.contains("baredit"), "se guardan en el estado");
    Controller other(perfectConfig(Heard(score)));
    other.restoreState(state);
    wait(other);
    const auto same = [](const std::vector<double>& a, const std::vector<double>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](double x, double y) { return near(x, y, 1e-9); });
    };
    check(other.snapshot().beats && same(linesOf(other), linesOf(c)) && same(timesOf(other), timesOf(c)), "y se recuperan iguales");
}

void testBarShift() {
    const auto score = steady();
    const auto song = scoreSong(score);
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, song);
    processAndWait(c, 100);
    const auto before = linesOf(c);
    const auto beats = timesOf(c);
    const double pulse = 0.6;

    check(c.shiftBar(before[6], 1, false), "el 1 va un tiempo despues, solo aqui");
    auto lines = linesOf(c);
    bool ok = lines.size() == before.size();
    for (std::size_t i = 0; ok && i < lines.size(); ++i) ok = near(lines[i], before[i] + (i == 6 ? pulse : 0), 0.002);
    check(ok, "solo se mueve ese compas");
    check(timesOf(c) == beats, "los pulsos no se tocan");
    check(c.snapshot().undoName == tx("poner el 1 un tiempo después"), "nombre: " + c.snapshot().undoName);
    c.undo();
    check(linesOf(c) == before, "deshacer");

    check(c.shiftBar(before[6], -1, true), "un tiempo antes, de aqui en adelante");
    lines = linesOf(c);
    ok = lines.size() >= before.size();
    for (std::size_t i = 0; ok && i < before.size(); ++i) ok = near(lines[i], before[i] - (i >= 6 ? pulse : 0), 0.002);
    check(ok, "se renumera desde ahi y lo anterior queda igual");
    check(c.snapshot().undoName == tx("poner el 1 un tiempo antes"), "nombre: " + c.snapshot().undoName);
    const double length = processAndWait(c, 100).result->audio->duration();
    c.shiftBar(linesOf(c)[10], 1, false);
    c.undo();
    const auto s = processAndWait(c, 100);
    check(s.result != nullptr, "se procesa con un compas de 3");
    if (s.result) {
        check(s.grid.time.barStart(8) - s.grid.time.barStart(7) == 4 && s.grid.time.barStart(7) - s.grid.time.barStart(6) == 3,
              "rejilla: un compas de 3 y despues de 4");
        check(std::abs(s.result->audio->duration() - length) < 0.02, "no se corta ni se repite audio");
    }
}

void testBarCount() {
    // El detector se ha saltado un pulso en el compas 5: "falta un tiempo aqui" deja bien lo de despues.
    std::vector<double> truth, heard;
    for (int i = 0; i < 48; ++i) truth.push_back(1.0 + 0.5 * i);
    heard = truth;
    heard.erase(heard.begin() + 18);
    std::vector<int> lines;
    for (int i = 0; i < static_cast<int>(heard.size()); i += 4) lines.push_back(i);
    auto bars = makeBarState(heard, lines);
    check(!near(bars.timeAt(bars.lines[6]), truth[24]), "antes, los compases de despues van corridos");
    BarEdit edit;
    edit.type = BarEdit::Type::count;
    edit.at = bars.timeAt(bars.lines[4]);
    edit.amount = 1;
    check(applyBarEdit(bars, edit, 4), "falta un tiempo");
    bool right = true;
    for (int j = 5; j < 11; ++j) right = right && near(bars.timeAt(bars.lines[static_cast<std::size_t>(j)]), truth[static_cast<std::size_t>(4 * j)], 0.03);
    check(right, "los compases de despues quedan bien");

    // Y al reves: un pulso de mas.
    heard = truth;
    heard.insert(heard.begin() + 19, truth[18] + 0.25);
    lines.clear();
    for (int i = 0; i < static_cast<int>(heard.size()); i += 4) lines.push_back(i);
    bars = makeBarState(heard, lines);
    edit.at = bars.timeAt(bars.lines[4]);
    edit.amount = -1;
    check(applyBarEdit(bars, edit, 4), "sobra un tiempo");
    right = true;
    for (int j = 5; j < 11; ++j) right = right && near(bars.timeAt(bars.lines[static_cast<std::size_t>(j)]), truth[static_cast<std::size_t>(4 * j)], 0.03);
    check(right, "los compases de despues quedan bien");

    const auto score = steady();
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, scoreSong(score));
    processAndWait(c, 100);
    const auto count = timesOf(c).size();
    check(c.recountBar(linesOf(c)[4], 1) && timesOf(c).size() == count + 1, "en la aplicacion: un pulso mas");
    check(c.snapshot().undoName == tx("añadir un tiempo"), "nombre: " + c.snapshot().undoName);
    check(c.recountBar(linesOf(c)[8], -1) && timesOf(c).size() == count, "y uno menos");
    check(c.snapshot().undoName == tx("quitar un tiempo"), "nombre: " + c.snapshot().undoName);
    check(processAndWait(c, 100).result != nullptr, "se procesa");
}

void testBarTap() {
    // Golpes: el 1 fuerte, los demas algo menos. La persona pulsa tarde, con temblor y una marca suelta.
    std::vector<double> onsets, downs, taps;
    std::vector<float> strength;
    for (int i = 0; i < 64; ++i) {
        onsets.push_back(2.0 + 0.5 * i);
        strength.push_back(i % 4 == 0 ? 1.0f : 0.7f);
        if (i % 4 == 0) downs.push_back(onsets.back());
    }
    const double jitter[] = {0.02, -0.03, 0.01, 0.025, -0.02, 0.0, -0.01, 0.03};
    for (int i = 0; i < 8; ++i) taps.push_back(downs[static_cast<std::size_t>(3 + i)] + 0.16 + jitter[i]);
    taps.push_back(downs[5] + 1.05); // suelta
    const auto fit = fitTaps(taps, onsets, strength, 2.0);
    check(std::abs(fit.offset - 0.16) < 0.04, "retraso estimado " + juce::String(fit.offset, 3) + " s");
    bool exact = fit.bars.size() == 8;
    for (std::size_t i = 0; exact && i < 8; ++i) exact = near(fit.bars[i], downs[3 + i]);
    check(exact && fit.rejected == 1, "8 compases exactos, 1 marca descartada (" + juce::String(fit.rejected) + ")");
    check(fitTaps({downs[2], downs[3]}, onsets, strength, 2.0).bars.empty(), "con dos marcas no se inventa nada");

    const auto score = steady();
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, scoreSong(score));
    processAndWait(c, 100);
    // Se desplaza a proposito un compas y se corrige marcando a mano.
    const auto before = linesOf(c);
    c.moveBar(before[6], before[6] + 0.3);
    std::vector<double> marks;
    for (int i = 4; i < 10; ++i) marks.push_back(score.downs[static_cast<std::size_t>(i)] + 0.12);
    const auto mine = c.fitTaps(marks);
    check(mine.bars.size() == 6 && near(mine.bars[2], score.downs[6], 0.005), "los propuestos caen en los golpes");
    check(c.applyTaps(mine.bars), "Aplicar");
    const auto s = c.snapshot();
    check(s.undoName == tx("marcar el 1 a mano"), "nombre: " + s.undoName);
    const auto lines = linesOf(c);
    bool ok = lines.size() == before.size();
    for (std::size_t i = 0; ok && i < lines.size(); ++i) ok = near(lines[i], before[i], 0.005);
    check(ok, "el tramo marcado queda bien y se une con el resto");
    int tapped = 0, outside = 0;
    for (const auto& l : s.barLines) {
        tapped += l.tapped;
        outside += l.tapped && (l.time < score.downs[4] - 0.1 || l.time > score.downs[9] + 0.1);
    }
    check(tapped == 6 && outside == 0, "solo afecta al tramo marcado");
    check(c.releaseBar(linesOf(c)[5]) && c.snapshot().beatEdits.bars.size() == 1, "Soltar quita el pasaje");
    check(processAndWait(c, 100).result != nullptr, "se procesa");
}

// Una cancion con un frenazo y otra con un cambio de tempo.
Score twoSections() {
    Score s;
    s.add(10, 120).add(1, 120, 90).add(8, 120).add(8, 96).add(8, 120);
    return s;
}

void testRespect() {
    const auto score = twoSections();
    const auto song = scoreSong(score);
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, song);
    auto s = processAndWait(c, 120);
    if (!s.result || s.sections.empty()) return check(false, "no hay tramos");
    const auto none = [](const Snapshot& x, int mode) {
        return std::all_of(x.sections.begin(), x.sections.end(), [mode](const SectionEntry& e) { return e.mode == mode; });
    };
    check(!s.settings.respectChanges && none(s, 0), "por defecto, tempo fijo");
    const auto fixedAudio = s.result->audio->frames();
    check(!c.saveState().contains(" respect="), "el estado no cambia si no se pide");

    c.setRespectChanges(true);
    wait(c);
    s = c.snapshot();
    check(none(s, 1) && s.result && s.result->audio->frames() != fixedAudio,
          "respetar cambios: todos los tramos se conservan (" + juce::String(static_cast<int>(s.sections.size())) + ")");
    check(s.undoName == tx("respetar los cambios"), "nombre: " + s.undoName);
    const double id = s.sections.front().id;
    c.setSectionMode(id, 0);
    wait(c);
    s = c.snapshot();
    check(s.sections.front().mode == 0 && s.settings.respectChanges &&
              std::count_if(s.sections.begin(), s.sections.end(), [](const SectionEntry& e) { return e.mode == 0; }) == 1,
          "una excepcion no cambia los demas");
    Controller other(perfectConfig(Heard(score)));
    other.restoreState(c.saveState());
    wait(other);
    check(other.snapshot().settings.respectChanges && other.snapshot().sections.front().mode == 0, "se guarda");
    c.setRespectChanges(false);
    wait(c);
    s = c.snapshot();
    check(none(s, 0) && s.result && s.result->audio->frames() == fixedAudio, "tempo fijo otra vez: como al principio");
}

// Compas corto, frenazo y un cambio de tempo: filas de varios tipos.
Score mixedSong() {
    Score s;
    s.add(8, 120).add(1, 120, 0, 3).add(8, 120).add(1, 120, 85).add(8, 120).add(8, 96).add(6, 120);
    return s;
}

void testListenReview() {
    const auto score = mixedSong();
    const auto song = scoreSong(score);
    PluginProcessor p(perfectConfig(Heard(score)));
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->showGuide(false);
    auto& c = p.controller();
    loadAndWait(c, song);
    processAndWait(c, 120);
    editor->refresh();
    check(editor->panel().isOpen(), "con algo que decidir, Revisar se abre solo");
    auto rows = editor->panel().review().rows();
    check(!rows.empty(), juce::String(static_cast<int>(rows.size())) + " filas");
    std::printf("  resumen: %s\n", editor->panel().review().summary().toRawUTF8());
    for (const auto* r : rows) std::printf("  fila: %s | %s\n", r->text().toRawUTF8(), r->item().primary.text.toRawUTF8());

    for (bool metronome : {false, true}) {
        c.player().setMetronome(metronome);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            rows = editor->panel().review().rows();
            auto* row = rows[i];
            const auto item = row->item();
            const auto range = listenRange(c.snapshot(), item.from, item.to);
            row->listenButton().onClick();
            const auto got = editor->listeningRange();
            const bool ok = editor->listening() && c.player().metronome() && c.player().isPlaying() && got == range &&
                            near(c.player().position(), range.first) && range.first < item.from + 0.01 &&
                            range.second > item.from && editor->waveform().highlight().second > editor->waveform().highlight().first;
            check(ok, "Escuchar " + clockText(item.from) + ": de " + juce::String(range.first, 2) + " a " + juce::String(range.second, 2));
            check(editor->panel().review().rows()[i]->listenButton().getButtonText().contains("Parar"), "el boton dice Parar");
            editor->panel().review().rows()[i]->listenButton().onClick();
            check(!editor->listening() && !c.player().isPlaying() && c.player().metronome() == metronome,
                  "al pulsar otra vez para y deja el metronomo como estaba");
        }
    }
    // Dos compases antes y dos despues.
    const auto lines = linesOf(c);
    const auto range = listenRange(c.snapshot(), lines[10], lines[10]);
    check(near(range.first, lines[8]) && near(range.second, lines[13]), "dos compases antes y dos despues");
    // Al llegar al final para solo, en las dos vistas.
    c.player().setMetronome(false);
    for (bool result : {false, true}) {
        editor->setViewResult(result);
        editor->listen("x", lines[10], lines[10]);
        editor->tickListening();
        check(editor->listening(), result ? "sonando (resultado)" : "sonando (original)");
        c.player().seek(editor->listeningRange().second + 0.5);
        editor->tickListening();
        check(!editor->listening() && !c.player().metronome(), "al llegar al final para y restaura el metronomo");
    }

    // Los botones de cada fila hacen lo que dicen.
    editor->setViewResult(false);
    bool tempo = false;
    for (auto* row : editor->panel().review().rows())
        if (row->item().kind == ReviewItem::Kind::tempo && !tempo) {
            tempo = true;
            row->primaryButton().onClick();
            wait(c);
            const auto s = c.snapshot();
            check(std::any_of(s.sections.begin(), s.sections.end(), [](const SectionEntry& e) { return e.mode != 0; }),
                  "Respetar aqui: ese tramo se conserva");
        }
    check(tempo, "hay una fila de tempo");

    // Textos visibles en todos los desplegables y botones.
    editor->panel().review().setAdvancedOpen(true);
    editor->refresh();
    juce::StringArray empty;
    const std::function<void(juce::Component&)> walk = [&](juce::Component& parent) {
        for (auto* child : parent.getChildren()) {
            if (auto* box = dynamic_cast<juce::ComboBox*>(child); box && box->getText().isEmpty()) empty.add(box->getTitle());
            if (auto* b = dynamic_cast<juce::TextButton*>(child); b && b->isVisible() && b->getButtonText().isEmpty())
                empty.add(b->getTitle());
            walk(*child);
        }
    };
    walk(*editor);
    check(empty.isEmpty(), "ningun control sin texto: " + empty.joinIntoString(", "));
}

// Simula arrastrar un tirador con el raton.
void dragWave(WaveformView& wave, juce::Point<float> from, juce::Point<float> to, bool alt = false) {
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier | (alt ? juce::ModifierKeys::altModifier : 0));
    const auto event = [&](juce::Point<float> at, bool dragged) {
        return juce::MouseEvent(source, at, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &wave, &wave, now, from, now, 1, dragged);
    };
    wave.mouseDown(event(from, false));
    if (from != to) wave.mouseDrag(event(to, true));
    wave.mouseUp(event(to, from != to));
}

void testBarUi() {
    const auto score = steady(32);
    const auto song = scoreSong(score);
    PluginProcessor p(perfectConfig(Heard(score)));
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    check(editor->guideVisible(), "la primera vez, la guia");
    editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    check(!editor->guideVisible(), "Escape la cierra");
    auto& c = p.controller();
    loadAndWait(c, song);
    processAndWait(c, 100);
    editor->refresh();
    editor->setViewResult(false);
    check(!editor->panel().isOpen(), "sin nada que decidir, el panel sigue cerrado");
    auto& wave = editor->waveform();
    check(!wave.showBeats() && !wave.markersVisible(), "por defecto, solo compases");
    editor->showRange(0, 24);
    const auto before = linesOf(c);
    const auto box = wave.barHandle(5);
    check(box.getWidth() >= 24 && box.getHeight() >= 24, "tirador de al menos 24 px");

    const auto xOf = [&](double time) { return box.getCentreX() + static_cast<float>((time - before[5]) / 24.0 * wave.getWidth()); };
    dragWave(wave, box.getCentre(), box.getCentre()); // un clic: se elige el compas, sin cambios
    check(editor->barStrip().isVisible() && linesOf(c) == before, "clic: sale la tira y nada cambia");
    check(editor->getLocalBounds().contains(editor->barStrip().getBounds()), "la tira cabe");
    editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    check(!editor->barStrip().isVisible(), "Escape la cierra");
    dragWave(wave, box.getCentre(), box.getCentre().translated(3, 0));
    check(linesOf(c) == before, "un tiron corto no mueve nada");
    wave.clearBars();

    // Iman: se suelta cerca del golpe siguiente.
    dragWave(wave, box.getCentre(), {xOf(score.beats[21] + 0.05), box.getCentreY()});
    editor->refresh();
    check(near(linesOf(c)[5], score.beats[21], 0.005), "con iman, al golpe (" + juce::String(linesOf(c)[5], 4) + ")");
    c.undo();
    editor->refresh();
    dragWave(wave, wave.barHandle(5).getCentre(), {xOf(before[5] + 0.31), box.getCentreY()}, true);
    editor->refresh();
    check(near(linesOf(c)[5], before[5] + 0.31, 0.002), "Alt: sin iman");
    check(c.snapshot().barLines[5].pinned, "queda fijado");

    // El resultado se actualiza solo tras una pausa, sin cambiar de vista.
    wait(c);
    editor->refresh();
    check(editor->outdated() && !c.snapshot().result, "queda sin actualizar");
    const auto now = juce::Time::getMillisecondCounter();
    check(!editor->autoUpdate(now + 100), "no de inmediato");
    check(editor->autoUpdate(now + PluginEditor::kUpdatePause + 500), "tras la pausa, procesa");
    wait(c);
    editor->refresh();
    check(c.snapshot().result && !editor->outdated() && !c.player().useResult(), "resultado al dia, en la misma vista");

    // Mover el "1" (la funcion que antes estaba en la burbuja).
    c.shiftBar(linesOf(c)[8], 1, false);
    editor->refresh();
    check(near(linesOf(c)[8], before[8] + 0.6, 0.002) && near(linesOf(c)[9], before[9], 0.002), "un tiempo despues, solo aqui");
    c.shiftBar(linesOf(c)[10], -1, true);
    editor->refresh();
    check(near(linesOf(c)[12], before[12] - 0.6, 0.002), "de aqui en adelante");
    c.releaseBar(linesOf(c)[5]);
    editor->refresh();
    check(near(linesOf(c)[5], before[5], 0.002), "soltado");

    // Marcar a mano. La T solo se captura mientras se marca.
    const juce::KeyPress t('t', juce::ModifierKeys(), 't');
    check(!editor->keyPressed(t), "fuera del modo, la T es del DAW");
    c.player().setMetronome(true);
    editor->startTapping(score.downs[16]);
    check(editor->tapping() && editor->tapCard().isVisible() && !c.player().metronome(), "modo marcar");
    check(editor->keyPressed(t), "en el modo, la T marca");
    editor->cancelTapping();
    check(!editor->tapping() && c.player().metronome() && !c.player().isPlaying(), "Cancelar restaura todo");
    const auto kept = c.snapshot().beatEdits;
    editor->startTapping(score.downs[18]);
    for (int i = 20; i < 25; ++i) editor->tapAt(score.downs[static_cast<std::size_t>(i)] + 0.13);
    editor->finishTapping();
    check(editor->tapCard().confirming() && c.snapshot().beatEdits == kept, "propone y no cambia nada todavia");
    editor->applyTapping();
    editor->refresh();
    check(!editor->tapping() && c.snapshot().beatEdits.bars.size() == kept.bars.size() + 1, "Aplicar");
    check(c.snapshot().undoName == tx("marcar el 1 a mano"), "con su nombre al deshacer");
}

void testLayout() {
    const auto score = mixedSong();
    PluginProcessor p(perfectConfig(Heard(score)));
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->showGuide(false);
    auto& c = p.controller();
    loadAndWait(c, scoreSong(score));
    processAndWait(c, 120);
    c.setRespectChanges(true);
    wait(c);
    c.pasteLyrics("una linea de la letra\notra linea de la letra\n"); // con la linea de letra, peor caso
    wait(c);
    editor->refresh();
    for (auto size : {std::pair{1000, 640}, std::pair{1200, 760}, std::pair{1440, 900}, std::pair{2400, 1500}}) {
        editor->setSize(size.first, size.second);
        for (bool open : {false, true}) {
            for (int drag : {0, 3000, 1}) { // panel a su alto, todo lo grande y todo lo pequeño que se deje
                Preferences(c.config().dataFolder).set("panelAlto", drag);
                editor->panel().setOpen(open);
                editor->refresh();
                const double share = static_cast<double>(editor->waveform().getHeight()) / size.second;
                check(share >= (open ? 0.45 : 0.60), juce::String(size.first) + "x" + juce::String(size.second) +
                      (open ? " panel abierto: onda " : " panel cerrado: onda ") + juce::String(juce::roundToInt(share * 100)) + " %");
                bool inside = true;
                for (auto* child : editor->getChildren())
                    if (child->isVisible() && !child->getBounds().isEmpty() && dynamic_cast<juce::TooltipWindow*>(child) == nullptr)
                        inside = inside && editor->getLocalBounds().contains(child->getBounds());
                if (!inside) check(false, "algo se sale de la ventana");
                if (!open) break;
            }
        }
    }
}
