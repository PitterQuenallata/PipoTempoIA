// Jalar audio, secciones en la linea de tempo, numeracion unica, seleccion y menus.

// Claqueta con algunos golpes fuera de su sitio; el detector "oye" la rejilla verdadera.
struct Loose {
    Score score;
    std::vector<double> played;
    explicit Loose(int bars = 16, int size = 4, const std::vector<std::pair<int, double>>& off = {{21, 0.04}, {38, -0.06}, {45, 0.17}}) {
        score.add(bars, 100, 0, size);
        played = score.beats;
        for (const auto& [beat, seconds] : off) played[static_cast<std::size_t>(beat)] += seconds;
    }
    juce::File song(const juce::String& name = "cancion.wav") const {
        return writeSong(name, synth::clickTrack(played, score.duration(), 44100, 2));
    }
};

double lineAt(const Snapshot& s, double beat) { return s.result->grid.seconds(beat); }

// Desfase del clic mas fuerte junto a ese instante del resultado, en ms (1e9 si no hay).
double clickAt(const pipo::AudioBuffer& a, double line, double reach = 0.2) {
    const auto first = static_cast<std::size_t>(std::max(0.0, (line - reach) * a.sampleRate));
    const auto last = std::min(a.frames(), static_cast<std::size_t>((line + reach) * a.sampleRate));
    float peak = 0;
    std::size_t at = first;
    for (auto i = first; i < last; ++i)
        if (std::abs(a.channels[0][i]) > peak) peak = std::abs(a.channels[0][i]), at = i;
    if (peak < 0.1f) return 1e9;
    return (static_cast<double>(at) / a.sampleRate - line) * 1000;
}

// Muestras distintas fuera de [from, to] (segundos).
std::size_t changedOutside(const pipo::AudioBuffer& a, const pipo::AudioBuffer& b, double from, double to) {
    if (a.frames() != b.frames()) return std::max(a.frames(), b.frames());
    std::size_t n = 0;
    for (std::size_t c = 0; c < a.channels.size(); ++c)
        for (std::size_t i = 0; i < a.frames(); ++i) {
            const double t = static_cast<double>(i) / a.sampleRate;
            if ((t < from || t > to) && a.channels[c][i] != b.channels[c][i]) ++n;
        }
    return n;
}

Snapshot settle(Controller& c) {
    wait(c);
    if (!c.snapshot().result) c.process();
    wait(c);
    return c.snapshot();
}

void testPull() {
    const Loose song;
    Controller c(perfectConfig(Heard(song.score)));
    loadAndWait(c, song.song());
    c.setCountIn(0);
    auto s = processAndWait(c, 100);
    if (!s.result) return check(false, "no hay resultado");
    const auto base = s.result->audio;
    check(std::abs(clickAt(*base, lineAt(s, 21)) - 40) < 2, "antes: el golpe 21 esta 40 ms tarde");

    // Rechazos.
    const auto did = s.undoName;
    auto out = c.alignAt(lineAt(s, 45), 1);
    check(out.result == PullOutcome::Result::noHit, "a 170 ms no hay golpe claro: no hace nada");
    out = c.alignAt(lineAt(s, 9), 1);
    check(out.result == PullOutcome::Result::already, "un golpe en su sitio: ya esta");
    const double hit = s.result->mapping.toSource(lineAt(s, 30));
    out = c.pullHit(hit, lineAt(s, 30) + 0.45, 1, false);
    check(out.result == PullOutcome::Result::tooMuch, "estirar demasiado: se niega");
    check(c.snapshot().pulled.empty() && c.snapshot().undoName == did, "nada cambio");

    // Arrastrar un golpe a la linea: a menos de 1 ms, y lo de fuera de la unidad, muestra a muestra igual.
    struct Case {
        int beat;
        double unit, before, after;
        const char* name;
    };
    for (const auto& k : {Case{21, 1, 1, 1, "negra"}, Case{38, 0.5, 0.5, 0.5, "corchea"}, Case{21, 1000, 1, 3, "compas"}}) {
        const double line = lineAt(s, k.beat);
        const double off = clickAt(*base, line);
        const double source = s.result->mapping.toSource(line + off / 1000);
        out = c.pullHit(source, line, k.unit, k.unit < 2); // en compases, "a la rejilla" es la linea de compas
        const auto after = settle(c);
        check(out.result == PullOutcome::Result::done, juce::String(k.name) + ": jalado");
        const double error = clickAt(*after.result->audio, line);
        check(std::abs(error) < 1.0, juce::String(k.name) + ": queda a " + juce::String(error, 3) + " ms");
        const double width = k.unit > 2 ? 4 : k.unit;
        const auto moved = changedOutside(*base, *after.result->audio, line - width * 0.6 - 0.03, line + width * 0.6);
        check(moved == 0, juce::String(k.name) + ": fuera de las lineas vecinas, identico (" + juce::String(static_cast<int>(moved)) + ")");
        check(after.pulled.size() == 1 && after.lost == 0, "una chincheta");
        c.undo();
        s = settle(c);
        check(changedOutside(*base, *s.result->audio, 1e9, 1e9 + 1) == 0, "Deshacer: el audio de antes");
    }

    // Alinear una seleccion: solo lo que esta un poco fuera.
    out = c.alignBars(lineAt(s, 0), lineAt(s, 64), 1);
    s = settle(c);
    check(out.result == PullOutcome::Result::done && out.count == 2 && std::abs(out.largestMs - 60) < 3,
          "se ajustaron " + juce::String(out.count) + " golpes, el mayor " + juce::String(out.largestMs, 1) + " ms");
    for (int beat : {21, 38})
        check(std::abs(clickAt(*s.result->audio, lineAt(s, beat))) < 1.0, "pulso " + juce::String(beat) + " en la linea");
    check(std::abs(clickAt(*s.result->audio, lineAt(s, 45), 0.25) - 170) < 2, "el de 170 ms se deja como estaba");
    check(changedOutside(*base, *s.result->audio, lineAt(s, 20) - 0.03, lineAt(s, 39)) == 0, "lo de fuera no cambia");

    {   // Un golpe a 30 ms: en una seleccion se respeta (es como se toco); pedido suelto, se alinea.
        const Loose mild(16, 4, {{21, 0.03}});
        Controller m(perfectConfig(Heard(mild.score)));
        loadAndWait(m, mild.song("leve.wav"));
        m.setCountIn(0);
        const auto ms = processAndWait(m, 100);
        const auto bulk = m.alignBars(lineAt(ms, 0), lineAt(ms, 64), 1);
        check(bulk.result != PullOutcome::Result::done && m.snapshot().pulled.empty(), "seleccion: 30 ms se dejan");
        const auto one = m.alignAt(lineAt(ms, 21), 1);
        check(one.result == PullOutcome::Result::done && std::abs(one.largestMs - 30) < 2, "suelto: se alinea");
    }

    // Combinado con la entrada, el tempo, una seccion y una pista.
    const auto lines = [&](const juce::String& what) {
        s = settle(c);
        if (!s.result) return check(false, what + ": sin resultado");
        const double lead = static_cast<double>(shownBar(s, 1) - 1) * 4;
        double worst = 0;
        for (int beat : {21, 38}) worst = std::max(worst, std::abs(clickAt(*s.result->audio, lineAt(s, beat + lead))));
        check(worst < 1.0 && s.lost == 0 && s.pulled.size() == 2, what + ": siguen en la linea (" + juce::String(worst, 3) + " ms)");
    };
    c.setCountIn(1);
    lines("con entrada");
    c.setTargetBpm(108);
    lines("a 108 BPM");
    check(c.setMarker(-1, 5, 7, 92, 0), "marcador sobre lo jalado");
    lines("con una seccion a 92");
    c.addStems({song.song("pista.wav")});
    lines("con una pista");
    check(s.result->files.size() == 2, "cancion y pista");
    if (s.result->files.size() == 2) {
        const auto stem = pipo::readWav(toPath(s.result->files[1]));
        check(std::abs(clickAt(stem, lineAt(s, 21 + 4))) < 1.0, "la pista se jala igual");
    }

    // Guardado.
    const auto state = c.saveState();
    Controller again(perfectConfig(Heard(song.score)));
    again.restoreState(state);
    wait(again);
    const auto r = settle(again);
    check(r.pulled.size() == 2 && r.result && changedOutside(*s.result->audio, *r.result->audio, 1e9, 2e9) == 0,
          "al reabrir: las mismas chinchetas y el mismo audio");

    // Soltar.
    check(c.releasePull(c.snapshot().pulled.front().at), "soltar");
    check(c.snapshot().pulled.size() == 1, "queda una");

    // Uno que ya no se puede aplicar se dice; nunca desaparece en silencio.
    auto xml = juce::parseXML(state);
    juce::XmlElement* pin = nullptr;
    std::function<void(juce::XmlElement&)> find = [&](juce::XmlElement& e) {
        for (auto* child : e.getChildIterator()) {
            if (child->hasTagName("flex") && pin == nullptr) pin = child, pin = child;
            find(*child);
        }
    };
    if (xml) find(*xml);
    check(pin != nullptr, "el estado guarda lo jalado");
    if (pin != nullptr && xml) {
        juce::XmlElement* parent = xml->findParentElementOf(pin);
        auto* copy = new juce::XmlElement(*pin);
        copy->setAttribute("at", pin->getDoubleAttribute("at") + 0.3); // otro golpe, a la misma linea
        parent->addChildElement(copy);
        Controller clash(perfectConfig(Heard(song.score)));
        clash.restoreState(xml->toString());
        wait(clash);
        const auto lost = settle(clash);
        check(lost.lost == 1, "uno no se puede aplicar (" + juce::String(lost.lost) + ")");
        const auto items = reviewItems(lost);
        check(!items.empty() && items.front().key == "perdidos" && items.front().primary.act == ReviewAct::undo,
              "Revisar lo dice y ofrece Deshacer");
    }
}

void testPullMetres() {
    for (const auto [size, metre] : {std::pair{3, pipo::Metre::threeFour}, std::pair{6, pipo::Metre::sixEight}}) {
        const Loose song(12, size, {{size * 4 + 1, 0.04}, {size * 7, 0.04}});
        Controller c(perfectConfig(Heard(song.score)));
        loadAndWait(c, song.song());
        c.setCountIn(0);
        c.setMetre(static_cast<int>(metre));
        auto s = processAndWait(c, 100);
        if (!s.result) return check(false, "no hay resultado");
        const juce::String name = pipo::metreName(metre);
        const auto base = s.result->audio;
        const auto beatOf = [&](double source) { return s.result->grid.beat(s.result->mapping.toResult(source)); };
        for (const auto [index, unit] : {std::pair{size * 4 + 1, 1.0}, std::pair{size * 4 + 1, 0.5}, std::pair{size * 7, 1000.0}}) {
            const double source = song.played[static_cast<std::size_t>(index)];
            const double line = s.result->grid.seconds(std::round(beatOf(source)));
            const auto out = c.pullHit(source, line, unit, unit < 2);
            const auto after = settle(c);
            const double error = clickAt(*after.result->audio, line);
            const double span = unit > 2 ? s.result->grid.seconds(static_cast<double>(size)) : 0.6 * unit;
            check(out.result == PullOutcome::Result::done && std::abs(error) < 1.0 &&
                      changedOutside(*base, *after.result->audio, line - span - 0.05, line + span) == 0,
                  name + " unidad " + juce::String(unit) + ": " + juce::String(error, 3) + " ms y lo demas igual");
            c.undo();
            s = settle(c);
        }
    }
}

// Tempo estable, frenazo de 3 compases y vuelta con la bateria mas fuerte.
void testDynamics() {
    Score score;
    score.add(16, 120).add(3, 112, 94).add(10, 120);
    auto audio = synth::clickTrack(score.beats, score.duration(), 44100, 2);
    const auto loud = static_cast<std::size_t>((score.downs[19] - 0.02) * 44100);
    for (auto& channel : audio.channels)
        for (std::size_t i = 0; i < channel.size(); ++i)
            if (i >= loud) channel[i] = juce::jlimit(-0.98f, 0.98f, channel[i] * 1.6f);
    Controller c(perfectConfig(Heard(score)));
    loadAndWait(c, writeSong("frena.wav", audio));
    c.setCountIn(0);
    const auto s = processAndWait(c, 120);
    const auto found = tempoSections(s);
    check(found.size() == 1 && found[0].fromBar >= 17 && found[0].fromBar <= 18 && found[0].toBar == 20,
          "un solo tramo, el frenazo: " + describe(s));
    int lines = 0;
    for (const auto& item : reviewItems(s))
        if (item.kind == ReviewItem::Kind::tempo) {
            ++lines;
            check(item.title.contains(tx("La canción se frena antes de volver")), item.title);
            check(item.primary.act == ReviewAct::respect || item.primary.act == ReviewAct::straighten,
                  "con " + item.primary.text + " a un clic");
        }
    check(lines == 1, "una sola linea en Revisar");
}

void testNumbering() {
    Score score;
    score.add(10, 120).add(4, 100).add(10, 120);
    PluginProcessor p(perfectConfig(Heard(score)));
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->showGuide(false);
    auto& c = p.controller();
    loadAndWait(c, scoreSong(score));
    auto s = processAndWait(c, 120);
    const double at = score.beats[40]; // primer pulso del compas 11 de la cancion
    for (int countIn : {2, 0, 1}) {
        c.setCountIn(countIn);
        s = settle(c);
        editor->refresh();
        const long long expected = 11 + countIn;
        const auto name = "entrada " + juce::String(countIn) + ": ";
        check(barNumberAt(s, at + 0.01) == expected && shownBar(s, 11) == expected && plainBar(s, expected) == 11, name + "compas");
        for (bool result : {false, true}) {
            editor->setViewResult(result);
            editor->refresh();
            auto& wave = editor->waveform();
            const auto& model = wave.model();
            const double view = model.toView(at);
            check(model.barNumber(std::round(model.beatAt(view))) == expected, name + (result ? "regla del resultado" : "regla del original"));
            check(positionText(s, at + 0.01) == juce::String(expected) + ".1", name + "posicion " + positionText(s, at + 0.01));
            wave.selectBars(wave.barAtView(view + 0.05), wave.barAtView(view + 0.05));
            check(editor->barStrip().title() == tx("Compás ") + juce::String(expected), name + editor->barStrip().title());
            wave.previewSection(1, 11, 12);
            check(wave.sectionDragText().startsWith(tx("Compás ") + juce::String(expected)), name + wave.sectionDragText());
            wave.previewSection(1, 0, 0);
            wave.clearBars();
            wave.setModel(model);
        }
        const auto time = positionTime(s, juce::String(expected) + ".3");
        check(time && near(*time, score.beats[42], 0.02), name + "escribir compas.tiempo lleva al sitio");
        const auto found = tempoSections(s);
        if (found.size() == 1) {
            check(shownBar(s, found[0].fromBar) == expected, name + "la seccion");
            const auto marks = tempoMarks(s);
            const bool listed = std::any_of(marks.begin(), marks.end(), [&](const TempoMark& m) { return m.bar == expected; });
            c.setAllSections(1);
            s = settle(c);
            const auto kept = tempoMarks(s);
            check(kept.size() == 3 && kept[1].bar == expected && tempoMapText(s).contains(juce::String(expected)),
                  name + "tabla del DAW: " + tempoSummary(kept));
            const auto midi = work.getChildFile("num.mid");
            writeMidi(s, true, midi);
            juce::MidiFile file;
            juce::FileInputStream stream(midi);
            file.readFrom(stream);
            bool placed = false;
            for (int t = 0; t < file.getNumTracks(); ++t)
                for (const auto* e : *file.getTrack(t))
                    if (e->message.isTempoMetaEvent() && std::abs(e->message.getTimeStamp() / file.getTimeFormat() - (expected - 1) * 4) < 0.5)
                        placed = true;
            check(placed || !listed, name + "el MIDI, en el mismo compas");
            c.setAllSections(0);
            s = settle(c);
        } else {
            check(false, "se esperaba un tramo: " + describe(s));
        }
    }
}

juce::StringArray textsOf(const std::vector<MenuEntry>& menu) {
    juce::StringArray out;
    for (const auto& e : menu) out.add(e.text);
    return out;
}

void testArrangeUi() {
    const Loose song(24, 4, {{37, 0.05}});
    PluginProcessor p(perfectConfig(Heard(song.score)));
    std::unique_ptr<PluginEditor> editor(static_cast<PluginEditor*>(p.createEditor()));
    editor->showGuide(false);
    editor->setSize(1000, 640);
    auto& c = p.controller();
    loadAndWait(c, song.song());
    c.setCountIn(0);
    processAndWait(c, 100);
    editor->refresh();
    check(c.player().useResult(), "tras Procesar se ve el resultado");
    auto& wave = editor->waveform();
    editor->showRange(0, 30);
    const auto xOfBar = [&](long long bar) {
        return static_cast<float>((wave.barView(bar) - 0.0) / 30.0 * wave.getWidth());
    };
    const float lane = kRuler + kLaneH / 2.0f, body = wave.getHeight() * 0.7f;
    using Zone = WaveformView::Zone;

    // Seleccion: arrastrando por la linea de tempo, con Mayus sobre la onda y con un clic en el numero.
    dragWave(wave, {xOfBar(5) + 8, lane}, {xOfBar(8) + 8, lane});
    check(wave.barSelection() == std::optional(std::pair<long long, long long>(5, 9)), "arrastrar por la linea elige 5 a 8");
    auto& strip = editor->barStrip();
    check(strip.isVisible() && strip.title() == "Compases 5 a 8", strip.title());
    check(editor->getLocalBounds().contains(strip.getBounds()), "la tira cabe");
    const auto box = wave.barSelectionBox().toNearestInt().translated(wave.getX(), wave.getY());
    check(!strip.getBounds().intersects(box), "sin tapar lo elegido");
    int buttons = 0;
    for (auto* child : strip.getChildren())
        if (child->isVisible() && dynamic_cast<juce::TextButton*>(child) != nullptr && child != &strip.close) ++buttons;
    check(buttons == 4, "cuatro acciones");
    strip.moveInside({-500, -500});
    check(editor->getLocalBounds().contains(strip.getBounds()), "arrastrarla no la saca de la ventana");
    strip.moveInside({200, 120});
    strip.onMoved();
    wave.clearBars();
    check(!strip.isVisible(), "se cierra");
    wave.selectBars(3, 3);
    check(std::abs(strip.getX() - 200) <= 2 && std::abs(strip.getY() - 120) <= 2, "recuerda donde se dejo");
    editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    check(!strip.isVisible() && !wave.barSelection(), "Escape la cierra");
    dragWave(wave, wave.barHandle(5).getCentre(), wave.barHandle(5).getCentre());
    check(wave.barSelection().has_value() && strip.isVisible(), "clic en el numero: se elige ese compas");
    dragWave(wave, {xOfBar(20) + 5, body}, {xOfBar(20) + 5, body});
    check(!wave.barSelection(), "un clic en otro sitio la cierra");

    // Con Mayus sobre la onda.
    {
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now = juce::Time::getCurrentTime();
        const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
        const juce::Point<float> from(xOfBar(12) + 20, body), to(xOfBar(13) + 20, body);
        const auto event = [&](juce::Point<float> at) {
            return juce::MouseEvent(source, at, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &wave, &wave, now, from, now, 1, at != from);
        };
        wave.mouseDown(event(from));
        wave.mouseDrag(event(to));
        wave.mouseUp(event(to));
        check(wave.barSelection() == std::optional(std::pair<long long, long long>(12, 14)), "Mayus + arrastrar la onda elige 12 y 13");
        wave.clearBars();
    }

    // Teclado.
    c.player().seek(*barSourceTime(c.snapshot(), 6) + 0.01);
    wave.setPlayhead(wave.model().toView(c.player().position()));
    wave.keyPressed(juce::KeyPress('.', juce::ModifierKeys(), '.'));
    wave.keyPressed(juce::KeyPress(';', juce::ModifierKeys::shiftModifier, ';'));
    wave.keyPressed(juce::KeyPress(':', juce::ModifierKeys::shiftModifier, ':'));
    check(wave.barSelection().has_value() && wave.barSelection()->second - wave.barSelection()->first >= 2, "coma y punto eligen y amplian");
    wave.clearBars();

    // Hacer seccion, y sus bordes.
    wave.selectBars(9, 12);
    strip.section.onClick();
    editor->refresh();
    auto s = c.snapshot();
    auto found = tempoSections(s);
    check(found.size() == 1 && found[0].fromBar == 9 && found[0].toBar == 13, "Hacer seccion: " + describe(s));
    if (found.size() != 1) return;
    s = settle(c);
    editor->refresh();
    editor->showRange(0, 30);
    auto area = wave.sectionBox(found[0].id);
    check(!area.isEmpty(), "se ve en la linea de tempo");
    for (float dx : {-5.0f, 0.0f, 5.0f}) {
        check(wave.targetAt({area.getX() + dx, lane}).zone == Zone::edgeStart, "borde izquierdo a " + juce::String(dx) + " px");
        check(wave.targetAt({area.getRight() + dx, lane}).zone == Zone::edgeEnd, "borde derecho a " + juce::String(dx) + " px");
    }
    check(wave.targetAt({area.getCentreX(), lane}).zone == Zone::block, "en medio: la seccion");
    check(wave.targetAt({xOfBar(20) + 8, lane}).zone == Zone::lane, "fuera: la linea");
    check(wave.targetAt({xOfBar(20) + 8, 6}).zone == Zone::ruler, "la regla");
    check(wave.targetAt({xOfBar(20) + 40, body}).zone == Zone::body, "la onda");
    // Un golpe gana al borde; lejos del golpe, el borde.
    editor->showRange(wave.barView(9) - 3, 6);
    area = wave.sectionBox(found[0].id);
    check(wave.targetAt({area.getX(), body}).zone == Zone::hit, "golpe sobre el borde: gana el golpe");
    check(wave.targetAt({area.getX(), lane}).zone == Zone::edgeStart, "en la linea de tempo: el borde");
    check(wave.targetAt({area.getX() + 2 + static_cast<float>(0.3 / 6 * wave.getWidth()), body}).zone == Zone::body, "entre golpes: la onda");
    editor->showRange(0, 30);
    area = wave.sectionBox(found[0].id);

    wave.previewSection(found[0].id, 8, 13);
    check(wave.sectionDragText() == tx("Compás 8 a 12 · va a 100 BPM"), wave.sectionDragText());
    wave.previewSection(found[0].id, 0, 0);
    wave.setModel(wave.model());
    dragWave(wave, {area.getX(), lane}, {xOfBar(7) + 2, lane});
    editor->refresh();
    found = tempoSections(c.snapshot());
    check(found.size() == 1 && found[0].fromBar == 7 && found[0].toBar == 13, "borde arrastrado al 7: " + describe(c.snapshot()));
    area = wave.sectionBox(found[0].id);
    dragWave(wave, {area.getRight(), lane}, {xOfBar(15) - 2, lane});
    editor->refresh();
    found = tempoSections(c.snapshot());
    check(found[0].toBar == 15, "el otro borde al 15");
    area = wave.sectionBox(found[0].id);
    const float middle = area.getCentreX();
    dragWave(wave, {middle, lane}, {middle + (xOfBar(3) - xOfBar(1)), lane});
    editor->refresh();
    found = tempoSections(c.snapshot());
    check(found[0].fromBar == 9 && found[0].toBar == 17, "arrastrar el medio la mueve: " + describe(c.snapshot()));
    c.undo();
    editor->refresh();
    found = tempoSections(c.snapshot());
    check(found[0].fromBar == 7, "Deshacer");
    wave.selectBars(8, 8);
    wave.keyPressed(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::altModifier, 0));
    editor->refresh();
    check(tempoSections(c.snapshot())[0].toBar == 16, "Alt + flecha: mueve el borde");
    wave.clearBars();
    editor->showRange(0, 30);

    // Menus.
    found = tempoSections(c.snapshot());
    area = wave.sectionBox(found[0].id);
    const auto section = textsOf(wave.menuFor({area.getCentreX(), lane}));
    check(section.joinIntoString("|") == tx("Escuchar|Tempo…|Respetar|Por pasos|Quitar"), section.joinIntoString("|"));
    const auto bar = textsOf(wave.menuFor(wave.barHandle(19).getCentre()));
    check(bar.joinIntoString("|") == tx("Escuchar|Alinear|Cambiar tempo…|4/4|3/4|2/4|6/8|Hacer sección"), bar.joinIntoString("|"));
    const float onBeat = xOfBar(20) + static_cast<float>(0.6 / 30 * wave.getWidth());
    const auto beat = textsOf(wave.menuFor({onBeat, body}));
    check(beat.contains("Alinear a la rejilla") && beat.contains(tx("Escuchar aquí")) &&
              beat.contains(tx("Este es el 1, de aquí en adelante")),
          beat.joinIntoString("|"));
    for (const auto& text : beat) check(!text.contains("Falta") && !text.contains("Sobra"), "sin botones de contar tiempos");
    wave.selectBars(19, 21);
    check(textsOf(wave.menuFor({xOfBar(20) + 4, body})).contains("Hacer secci\xc3\xb3n") ||
              textsOf(wave.menuFor({xOfBar(20) + 4, body})).contains(tx("Hacer sección")),
          "sobre la seleccion, su menu");
    wave.clearBars();

    editor->runMenu(MenuAct::metre34, wave.targetAt({xOfBar(20) + 8, lane}));
    editor->refresh();
    s = c.snapshot();
    const bool metred = std::any_of(s.sections.begin(), s.sections.end(), [](const SectionEntry& e) { return e.sign != 0; });
    check(metred, "Cambiar compas desde el menu");
    s = settle(c);
    const auto signs = tempoMarks(s);
    check(std::any_of(signs.begin(), signs.end(), [](const TempoMark& m) { return m.numerator == 3 && m.denominator == 4; }),
          "marcador 3/4: " + tempoSummary(signs));
    const auto midi = work.getChildFile("compas.mid");
    writeMidi(s, true, midi);
    juce::MidiFile file;
    juce::FileInputStream stream(midi);
    int signatures = 0;
    if (file.readFrom(stream))
        for (int t = 0; t < file.getNumTracks(); ++t)
            for (const auto* e : *file.getTrack(t)) signatures += e->message.isTimeSignatureMetaEvent();
    check(signatures >= 3, "el MIDI lleva 4/4, 3/4 y 4/4");
    c.undo();
    editor->refresh();
    editor->showRange(0, 30);

    // "+ Marcador" y doble clic: el tempo se escribe en la tira, sin ventanas.
    editor->addMarkerAt(19);
    check(strip.editing() && strip.bpm.isVisible() && strip.title().startsWith("Compases 19"), "marcador: " + strip.title());
    check(editor->getLocalBounds().contains(strip.getBounds()), "la tira con el tempo cabe");
    strip.bpm.setText("90", false);
    strip.apply.onClick();
    editor->refresh();
    s = c.snapshot();
    found = tempoSections(s);
    check(found.size() == 2 && found.back().bpm == 90 && found.back().fromBar == 19 && found.back().toEnd, "90 hasta el final: " + describe(s));
    check(!strip.isVisible(), "y se cierra");
    s = settle(c);
    editor->refresh();
    const auto marks = tempoMarks(s);
    check(marks.size() >= 2 && marks.back().bpm == 90 && marks.back().bar == 19, tempoSummary(marks));
    c.removeSection(found.back().id);
    check(tempoSections(c.snapshot()).size() == 1, "Quitar");
    s = settle(c);
    editor->refresh();

    // Jalar un golpe con el raton.
    const double source = song.played[37];
    const double origin = wave.model().toView(source) - 2;
    editor->showRange(origin, 4);
    const auto x = [&](double view) { return static_cast<float>((view - origin) / 4.0 * wave.getWidth()); };
    const double from = wave.model().toView(source), to = wave.nearestLine(from, 1);
    check(wave.targetAt({x(from) + 6, body}).zone == Zone::hit, "el golpe se agarra a 6 px");
    check(wave.offsetText(source) == tx("está 50 ms tarde"), wave.offsetText(source));
    dragWave(wave, {x(from), body}, {x(to) + 5, body});
    check(c.snapshot().pulled.size() == 1, "jalado");
    check(editor->hintText().contains("jalado"), editor->hintText());
    s = settle(c);
    editor->refresh();
    check(std::abs(clickAt(*s.result->audio, to)) < 1.0, "en la linea: " + juce::String(clickAt(*s.result->audio, to), 3) + " ms");
    const auto pinned = textsOf(wave.menuFor({x(to), body}));
    check(pinned.contains("Soltar"), pinned.joinIntoString("|"));
    const auto aimed = wave.targetAt({x(to), body});
    editor->runMenu(MenuAct::release, aimed);
    check(c.snapshot().pulled.empty(), "Soltar");
    s = settle(c);
    editor->refresh();
    c.player().seek(source);
    wave.keyPressed(juce::KeyPress('q', juce::ModifierKeys(), 'q'));
    check(c.snapshot().pulled.size() == 1 && editor->hintText().contains(tx("Se ajustó 1 golpe: 50 ms")), editor->hintText());

    // Posicion compas.tiempo.
    s = settle(c);
    editor->refresh();
    editor->goTo("7.3");
    check(near(c.player().position(), song.score.beats[26], 0.02), "ir a 7.3: " + juce::String(c.player().position(), 3));
    check(positionText(c.snapshot(), c.player().position() + 0.01) == "7.3", positionText(c.snapshot(), c.player().position() + 0.01));
    editor->goTo("hola");
    check(editor->hintText().contains("87.3"), "lo que no es una posicion se explica");

    // Antes de que empiece el resultado se dice su principio, no un numero sin sentido.
    check(positionText(c.snapshot(), -1.0e7) == "1.1" && positionText(c.snapshot(), 0.0) == "1.1", "al principio: " + positionText(c.snapshot(), 0.0));

    // La cancion original se llama asi y se dice por que su metronomo sigue a la cancion.
    bool named = false;
    for (auto* child : editor->getChildren())
        if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == tx("Canción original")) named = true;
    check(named, "boton \"Cancion original\"");
}
