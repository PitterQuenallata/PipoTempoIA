// Pruebas de las ediciones: marcadores fijos, renumeracion, recortes, stems, deshacer y estado.

// Cancion de clics con deriva; el beat 20 va 30 ms tarde respecto a la curva ("groove").
struct ClickSong {
    std::vector<double> beats;
    juce::File file;
    pipo::AudioBuffer audio;
};

ClickSong clickSong(const juce::String& name, double groove = 0.03, double duration = 40) {
    ClickSong s;
    s.beats = synth::beatTimes({}, 0.5, duration);
    s.beats[20] += groove;
    s.audio = synth::clickTrack(s.beats, duration, 44100, 2);
    s.file = writeSong(name, s.audio);
    return s;
}

Controller::Config classicConfig() { return {work.getChildFile("sin_modelo.onnx"), work.getChildFile("datos")}; }

// Principio del ataque mas cercano a `time` (primer sample por encima del umbral).
double onsetNear(const pipo::AudioBuffer& a, double time, double window = 0.06, float threshold = 0.1f) {
    const auto from = static_cast<std::size_t>(std::max(0.0, (time - window) * a.sampleRate));
    const auto to = std::min(a.frames(), static_cast<std::size_t>((time + window) * a.sampleRate));
    for (auto i = from; i < to; ++i)
        if (std::abs(a.channels[0][i]) > threshold) return static_cast<double>(i) / a.sampleRate;
    return -1e9;
}

bool increasing(const std::vector<double>& t) {
    for (std::size_t i = 1; i < t.size(); ++i)
        if (!(t[i] > t[i - 1])) return false;
    return true;
}

std::vector<double> timesOf(const Controller& c) { return c.snapshot().beats->analysis.map.beatTimes(); }

void testAnchor() {
    const auto song = clickSong("clics.wav");
    Controller c(classicConfig());
    loadAndWait(c, song.file);
    if (!c.snapshot().beats) return check(false, "sin analisis");
    const auto before = timesOf(c);
    const int k = c.snapshot().beats->indexNear(song.beats[20]);
    const double shown = before[static_cast<std::size_t>(k)];
    const double snapped = c.snapToOnset(shown, 0.08);
    check(std::abs(snapped - song.beats[20]) < 0.003, "el iman encuentra el ataque (" + juce::String((snapped - song.beats[20]) * 1000, 2) + " ms)");
    check(c.moveBeat(k, snapped), "mover el marcador");
    auto s = c.snapshot();
    const auto times = timesOf(c);
    check(times.size() == before.size() && increasing(times), "mapa monotono y con los mismos beats");
    check(s.beats->anchor[static_cast<std::size_t>(k)] >= 0 && times[static_cast<std::size_t>(k)] == snapped, "el mapa pasa exactamente por el marcador");
    double far = 0, near = 0;
    for (int i = 0; i < static_cast<int>(times.size()); ++i) {
        const double d = std::abs(times[static_cast<std::size_t>(i)] - before[static_cast<std::size_t>(i)]);
        if (std::abs(i - k) > 4) far = std::max(far, d);
        else if (i != k) near = std::max(near, d);
    }
    check(far < 0.002 && near < 0.035, "los vecinos siguen suavizados (cerca " + juce::String(near * 1000, 1) + ", lejos " + juce::String(far * 1000, 2) + " ms)");

    s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    const double grid = s.result->mapping.toResult(snapped);
    check(std::abs(grid * 111 / 60 - std::round(grid * 111 / 60)) < 1e-9, "el marcador cae en un pulso de la rejilla");
    const double error = (onsetNear(*s.result->audio, grid) - grid) - (onsetNear(song.audio, snapped) - snapped);
    check(std::abs(error) < 0.001, "en el audio de salida: error " + juce::String(error * 1000, 3) + " ms");

    // Un marcador movido a un sitio cualquiera tambien se respeta, y sobrevive a cambiar de BPM.
    const double arbitrary = before[40] + 0.045;
    c.moveBeat(c.snapshot().beats->indexNear(before[40]), arbitrary);
    s = processAndWait(c, 112);
    if (!s.result) return check(false, "no hay resultado");
    const int j = s.beats->indexNear(arbitrary);
    check(timesOf(c)[static_cast<std::size_t>(j)] == arbitrary, "se conserva al cambiar de BPM");
    const double expected = s.result->mapping.toResult(arbitrary);
    check(std::abs(expected * 112 / 60 - std::round(expected * 112 / 60)) < 1e-9, "y sigue en la rejilla");

    // Arrastrar mas alla del vecino no cruza.
    c.moveBeat(10, 1000.0);
    check(increasing(timesOf(c)), "no se cruzan marcadores");
    check(c.resetBeat(10), "restablecer un marcador");
    c.resetBeats();
    check(timesOf(c) == before && c.snapshot().beatEdits.empty(), "restablecer todos vuelve al mapa detectado");
}

void testMarkers() {
    const auto song = clickSong("clics.wav");
    Controller c(classicConfig());
    loadAndWait(c, song.file);
    if (!c.snapshot().beats) return check(false, "sin analisis");
    const auto before = timesOf(c);
    const auto viewOf = [&] { return ViewModel{c.snapshot(), false}; };
    const auto numbersOk = [&] {
        const auto v = viewOf();
        const int size = v.beatsPerBar(), n = static_cast<int>(v.data.beats->analysis.map.beatTimes().size());
        for (int i = 1; i < n; ++i) {
            const auto step = v.barNumber(i) - v.barNumber(i - 1);
            if (step != (v.isDownbeat(i) ? 1 : 0)) return false;
        }
        return size > 0;
    };
    check(numbersOk(), "numeracion de compases correcta");
    check(c.deleteBeat(12), "borrar un marcador");
    auto t = timesOf(c);
    check(t.size() == before.size() - 1 && increasing(t) && std::abs(t[12] - before[13]) < 0.2 && numbersOk(),
          "se renumera al borrar");
    check(c.addBeat(before[12]), "anadirlo de nuevo");
    t = timesOf(c);
    check(t.size() == before.size() && t[12] == before[12] && std::abs(t[13] - before[13]) < 0.02 && numbersOk(),
          "se renumera al anadir");
    check(c.addBeat(0.5 * (before[30] + before[31])), "anadir entre dos pulsos");
    check(timesOf(c).size() == before.size() + 1 && increasing(timesOf(c)) && numbersOk(), "monotono con el nuevo");
    check(!c.addBeat(before[5] + 0.02), "no se anade encima de otro");
    c.resetBeats();
    c.setOne(6);
    check(viewOf().isDownbeat(6) && !viewOf().isDownbeat(4) && numbersOk(), "este es el 1");
    const auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    const double at = s.result->mapping.toResult(timesOf(c)[6]) * 111 / 60 / s.result->plan.beatsPerBar;
    check(std::abs(at - std::round(at)) < 0.01, "el 1 elegido cae en linea de compas en la salida (" + juce::String(at, 3) + ")");
    c.shiftDownbeat(1);
    check(viewOf().isDownbeat(7) && !viewOf().isDownbeat(6), "mover el 1 elegido");
    c.resetBeats();
    for (int i = static_cast<int>(timesOf(c).size()) - 1; i >= 0 && c.deleteBeat(i); --i) {}
    check(timesOf(c).size() >= 4 && c.snapshot().error.isNotEmpty(), "no deja quedarse sin pulsos: " + c.snapshot().error);
}

// Error (ms) de cada clic respecto a la rejilla, a partir de `from` segundos.
double gridError(const pipo::AudioBuffer& a, double bpm, double from, double to, double reference) {
    double worst = 0;
    const double period = 60.0 / bpm;
    for (int k = static_cast<int>(std::ceil(from / period)); k * period < to; ++k) {
        const double found = onsetNear(a, k * period + reference, 0.04, 0.05f);
        worst = std::max(worst, std::abs(found - k * period - reference) * 1000);
    }
    return worst;
}

void testClips() {
    const auto song = clickSong("clics.wav", 0);
    auto half = song.audio;
    for (auto& ch : half.channels)
        for (auto& v : ch) v *= 0.5f;
    const auto stem = writeSong("bajo.wav", half);
    const auto original = juce::File(song.file).getSize();
    const auto modified = song.file.getLastModificationTime();
    Controller c(classicConfig());
    loadAndWait(c, song.file);
    c.setCountIn(false); // la cuenta viene puesta: aqui se prueba sin ella
    c.addStems({stem});
    wait(c);
    check(!c.addClip({ClipOp::Type::remove, 0, 4}), "sin resultado no hay recortes");
    auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    const auto base = s.result->audio;
    const double period = 60.0 / 111, length = base->duration();
    const double reference = onsetNear(*base, 16 * period, 0.04, 0.05f) - 16 * period;
    const double baseError = gridError(*base, 111, 4, 30, reference);
    check(baseError < 3, "rejilla antes de editar: " + juce::String(baseError, 3) + " ms");

    const auto edit = [&](ClipOp op) {
        check(c.addClip(op), "aplica recorte");
        wait(c);
        s = c.snapshot();
        return s.result != nullptr;
    };
    // Borrar un compas: lo posterior sigue en la rejilla.
    if (!edit({ClipOp::Type::remove, 16, 20})) return check(false, "sin resultado");
    check(std::abs(s.result->audio->duration() - (length - 4 * period)) < 0.001, "dura un compas menos");
    double worst = 0;
    for (int k = 16; k * period < 25; ++k) { // el clic k es el k+4 de antes
        const double was = onsetNear(*base, (k + 4) * period + reference, 0.04, 0.05f) - (k + 4) * period;
        const double now = onsetNear(*s.result->audio, k * period + reference, 0.04, 0.05f) - k * period;
        worst = std::max(worst, std::abs(now - was) * 1000);
    }
    check(worst < 1.0, "los pulsos posteriores no se mueven: " + juce::String(worst, 3) + " ms");
    float jump = 0;
    const auto seam = static_cast<std::size_t>(16 * period * 44100);
    for (auto i = seam - 600; i < seam - 1; ++i)
        jump = std::max(jump, std::abs(s.result->audio->channels[0][i + 1] - s.result->audio->channels[0][i]));
    check(jump < 0.2f, "sin chasquido en el corte (" + juce::String(jump, 4) + ")");
    check(std::abs(s.result->mapping.toResult(s.result->mapping.toSource(10 * period)) - 10 * period) < 1e-6 &&
              std::abs(s.result->mapping.toResult(s.result->mapping.toSource(30 * period)) - 30 * period) < 1e-6,
          "la escucha A/B sigue los cortes");

    edit({ClipOp::Type::trim, 4, 48});
    check(std::abs(s.result->audio->duration() - 44 * period) < 0.001, "recorte a 44 pulsos");
    check(gridError(*s.result->audio, 111, 0.3, 20, reference) < 3, "recortado, sigue en la rejilla");
    edit({ClipOp::Type::silence, 8, 12});
    float inside = 0;
    for (auto i = static_cast<std::size_t>(8.05 * period * 44100); i < static_cast<std::size_t>(11.95 * period * 44100); ++i)
        inside = std::max(inside, std::abs(s.result->audio->channels[0][i]));
    check(inside == 0, "silencio");
    const auto beatPeak = [&](int k) {
        float p = 0;
        for (auto i = static_cast<std::size_t>((k * period - 0.02) * 44100); i < static_cast<std::size_t>((k * period + 0.05) * 44100); ++i)
            p = std::max(p, std::abs(s.result->audio->channels[0][i]));
        return p;
    };
    check(beatPeak(12) > 0.1f, "el golpe siguiente al silencio sigue entero");
    const float level = beatPeak(14);
    edit({ClipOp::Type::gain, 13, 16, -6.0});
    check(std::abs(beatPeak(14) / level - 0.501f) < 0.01f, "ganancia de -6 dB");
    edit({ClipOp::Type::fadeIn, 16, 24});
    edit({ClipOp::Type::fadeOut, 24, 32});
    check(beatPeak(17) < beatPeak(22) && beatPeak(31) < beatPeak(25), "fundidos de entrada y salida");

    // Las mismas ediciones en el stem, en memoria y en disco.
    const auto a = pipo::readWav(toPath(s.result->files[0])), b = pipo::readWav(toPath(s.result->files[1]));
    double difference = a.frames() == b.frames() ? 0 : 1;
    for (std::size_t i = 0; difference < 1 && i < a.frames(); ++i)
        difference = std::max(difference, std::abs(0.5 * a.channels[0][i] - b.channels[0][i]));
    check(difference < 0.01, "mismos recortes en la pista (diferencia " + juce::String(difference, 5) + ")");
    check(c.rendersFolder().getNumberOfChildFiles(juce::File::findDirectories) == 1, "no acumula archivos intermedios");
    check(song.file.getSize() == original && song.file.getLastModificationTime() == modified, "el original no se toca");
    check(c.networkRuns() == 0, "sin red");
}

void testUndo() {
    const auto song = clickSong("clics.wav");
    Controller c(config());
    loadAndWait(c, song.file);
    const int runs = c.networkRuns();
    if (!c.snapshot().beats) return check(false, "sin analisis");
    check(!c.snapshot().canUndo && !c.snapshot().canRedo, "historial vacio");
    const auto before = timesOf(c);
    c.moveBeat(10, before[10] + 0.02);
    const auto moved = timesOf(c);
    c.setTargetBpm(111);
    auto s = processAndWait(c, 111);
    if (!s.result) return check(false, "no hay resultado");
    const auto plain = s.result->audio;
    c.addClip({ClipOp::Type::remove, 8, 12});
    wait(c);
    const auto cut = c.snapshot().result->audio;
    c.undo();
    wait(c);
    s = c.snapshot();
    check(s.result && s.result->audio->channels == plain->channels && s.canRedo, "deshacer el recorte");
    c.redo();
    wait(c);
    check(c.snapshot().result && c.snapshot().result->audio->channels == cut->channels, "rehacer el recorte");
    const auto state = c.saveState();

    c.undo();
    c.undo(); // el BPM
    c.undo(); // el marcador
    wait(c);
    check(timesOf(c) == before && c.snapshot().settings.targetBpm == 0 && !c.snapshot().result, "deshacer hasta el principio");
    c.redo();
    wait(c);
    check(timesOf(c) == moved, "rehacer el marcador");
    c.redo();
    c.redo();
    wait(c);
    check(c.snapshot().settings.targetBpm == 111 && c.snapshot().clips.size() == 1, "rehacer todo");
    c.restoreAll();
    wait(c);
    check(timesOf(c) == before && c.snapshot().clips.empty(), "restaurar");
    c.undo();
    wait(c);
    check(timesOf(c) == moved && c.snapshot().clips.size() == 1, "y se puede deshacer");

    Controller other(config());
    other.restoreState(state);
    wait(other);
    check(other.snapshot().beats && timesOf(other) == moved && other.snapshot().clips == c.snapshot().clips &&
              other.snapshot().beatEdits == c.snapshot().beatEdits,
          "el estado guarda marcadores y recortes");
    other.process();
    wait(other);
    s = other.snapshot();
    check(s.result && s.result->audio->channels == cut->channels, "mismo audio tras recuperar");
    check(c.networkRuns() == runs && other.networkRuns() == (hasModel() ? 1 : 0), "sin repetir la red");
}
