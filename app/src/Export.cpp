#include "Export.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

#include "Naming.h"
#include "Text.h"

namespace pipoapp {
namespace {

struct Placed {
    double beat = 0; // pulsos desde el principio de la salida
    pipo::Chord chord;
};

// Acordes colocados en la rejilla de salida (haya o no resultado procesado).
std::vector<Placed> placed(const Snapshot& s) {
    std::vector<Placed> out;
    for (auto c : viewChords(s, s.result != nullptr)) {
        if (c.root < 0 || !s.beats) continue;
        double beat = s.result ? s.result->grid.beat(c.start)
                               : s.beats->analysis.map.beatAt(c.start) - s.grid.firstBeat + s.grid.leadBeats;
        c.root = (c.root + s.transpose + 120) % 12;
        out.push_back({std::max(0.0, beat), c});
    }
    return out;
}

// El mapa del audio que se ve: el del resultado (con cuenta y recortes) o el previsto.
pipo::TimeGrid shownGrid(const Snapshot& s, double bpm) {
    if (s.result) return s.result->grid;
    if (!s.grid.time.empty()) return s.grid.time;
    return pipo::TimeGrid::constant(bpm, std::max(1, s.grid.beatsPerBar));
}

int shownKey(const Snapshot& s) { return s.harmony && s.harmony->key >= 0 ? (s.harmony->key + s.transpose + 120) % 12 : -1; }

// --- Letra ---

// Lo que suena de una linea en un sitio de la vista: la linea entera, o las palabras que quedan.
struct Sung {
    double start = 0, end = 0;
    juce::StringArray words;
    std::vector<std::pair<double, double>> times; // por palabra; -1 sin tiempo
};

std::vector<Sung> sung(const Snapshot& s, bool result) {
    std::vector<Sung> out;
    for (const auto& place : viewLyrics(s, result)) {
        const auto& line = s.lyrics->lines[static_cast<std::size_t>(place.line)];
        const auto timed = std::count_if(line.words.begin(), line.words.end(), [](const Word& w) { return w.timed(); });
        const bool whole = static_cast<std::ptrdiff_t>(place.words.size()) == timed;
        Sung x{place.start, place.end, {}, {}};
        for (int i = 0; i < static_cast<int>(line.words.size()); ++i) {
            const auto found = std::find_if(place.words.begin(), place.words.end(), [i](const ViewWord& w) { return w.word == i; });
            if (found == place.words.end() && !whole) continue; // cortada o en otro trozo
            x.words.add(line.words[static_cast<std::size_t>(i)].text);
            x.times.push_back(found == place.words.end() ? std::pair{-1.0, -1.0} : std::pair{found->start, found->end});
        }
        if (!x.words.isEmpty()) out.push_back(std::move(x));
    }
    return out;
}

juce::String two(long long v) { return juce::String(v).paddedLeft('0', 2); }
juce::String lrcTime(double seconds) {
    const auto cs = std::llround(std::max(0.0, seconds) * 100);
    return "[" + two(cs / 6000) + ":" + two(cs / 100 % 60) + "." + two(cs % 100) + "]";
}
juce::String srtTime(double seconds) {
    const auto ms = std::llround(std::max(0.0, seconds) * 1000);
    return two(ms / 3600000) + ":" + two(ms / 60000 % 60) + ":" + two(ms / 1000 % 60) + "," +
           juce::String(ms % 1000).paddedLeft('0', 3);
}

struct ChordText {
    int column = 0;
    juce::String name;
};

// Los acordes encima, sin pisarse; si hace falta se separan.
juce::String chordRow(const std::vector<ChordText>& chords) {
    juce::String row;
    for (const auto& c : chords) {
        const int column = std::max(c.column, row.isEmpty() ? 0 : row.length() + 1);
        row << juce::String::repeatedString(" ", column - row.length()) << c.name;
    }
    return row;
}

juce::String lyricChordSheet(const Snapshot& s, bool result, bool latin, bool simple) {
    const int shift = s.transpose - s.capo; // lo que se digita
    const int key = s.harmony && s.harmony->key >= 0 ? (s.harmony->key + shift + 120) % 12 : -1;
    const Naming names(latin, key, s.harmony && s.harmony->minor);
    auto chords = viewChords(s, result);
    if (simple) chords = simplified(chords);
    chords.erase(std::remove_if(chords.begin(), chords.end(), [](const pipo::Chord& c) { return c.root < 0; }), chords.end());

    juce::String out;
    out << s.songFile.getFileNameWithoutExtension() << "\n";
    if (shownKey(s) >= 0) out << "Tono: " << Naming(latin, shownKey(s), s.harmony->minor).key(shownKey(s), s.harmony->minor) << "\n";
    if (s.capo > 0) out << "Cejilla: traste " << s.capo << tx(" (los acordes son las posiciones con la cejilla puesta)") << "\n";
    out << (result ? tx("Versión procesada a ") + bpmText(s.result->plan.targetBpm) + " BPM" : tx("Canción original")) << "\n\n";

    const auto places = sung(s, result);
    std::size_t next = 0;
    const pipo::Chord* sounding = nullptr;
    juce::String shown; // ultimo acorde escrito
    const auto name = [&](const pipo::Chord& c) { return names.chord(c, shift); };
    const auto instrumental = [&](double until) {
        juce::StringArray between;
        while (next < chords.size() && chords[next].start < until - 0.15) {
            sounding = &chords[next++];
            between.add(name(*sounding));
        }
        if (!between.isEmpty()) out << "[Instrumental]  " << between.joinIntoString("  ") << "\n\n", shown = between[between.size() - 1];
    };
    for (std::size_t i = 0; i < places.size(); ++i) {
        const auto& line = places[i];
        instrumental(line.start - 0.35);
        const juce::String text = line.words.joinIntoString(" ");
        std::vector<int> column;
        for (int w = 0, at = 0; w < line.words.size(); at += line.words[w].length() + 1, ++w) column.push_back(at);
        std::vector<ChordText> row;
        const double until = i + 1 < places.size() ? std::min(line.end, places[i + 1].start - 0.35) : line.end;
        while (next < chords.size() && chords[next].start < std::max(until, line.start + 0.05)) {
            const auto& c = chords[next++];
            sounding = &c;
            // La palabra que se canta cuando entra el acorde y, dentro de ella, la silaba.
            int word = 0;
            for (int w = 0; w < line.words.size(); ++w)
                if (line.times[static_cast<std::size_t>(w)].first >= 0 && line.times[static_cast<std::size_t>(w)].first <= c.start + 0.15)
                    word = w;
            int at = column[static_cast<std::size_t>(word)];
            const auto [from, to] = line.times[static_cast<std::size_t>(word)];
            if (from >= 0 && c.start > from + 0.15 && to > from) {
                if (c.start >= to - 0.05) { // entra entre dos palabras: sobre la siguiente
                    at = word + 1 < line.words.size() ? column[static_cast<std::size_t>(word + 1)] : text.length() + 1;
                } else {
                    const auto starts = syllableStarts(line.words[word]);
                    const double part = (c.start - from) / (to - from);
                    const int k = std::min(static_cast<int>(starts.size()) - 1, static_cast<int>(part * static_cast<double>(starts.size())));
                    at += starts[static_cast<std::size_t>(std::max(0, k))];
                }
            }
            row.push_back({at, name(c)});
        }
        // El acorde que viene sonando se repite al principio si la linea no empieza con uno.
        if (sounding != nullptr && (row.empty() || row.front().column > 0)) {
            const pipo::Chord* before = nullptr;
            for (const auto& c : chords)
                if (c.start <= line.start + 0.15 && c.end > line.start + 0.15) before = &c;
            if (before != nullptr && (row.empty() || name(*before) != row.front().name))
                row.insert(row.begin(), {0, name(*before)});
        }
        if (!row.empty()) out << chordRow(row) << "\n", shown = row.back().name;
        out << text << "\n";
    }
    instrumental(std::numeric_limits<double>::max());
    juce::StringArray untimed;
    for (const auto& line : s.lyrics->lines)
        if (!line.timed()) untimed.add(line.text());
    if (!untimed.isEmpty()) out << "\n" << tx("Líneas sin hora (sin acordes):") << "\n" << untimed.joinIntoString("\n") << "\n";
    return out;
}

} // namespace

std::vector<int> syllableStarts(const juce::String& word) {
    const int n = word.length();
    static const juce::String vowels = tx("aeiouáéíóúüAEIOUÁÉÍÓÚÜ"), strong = tx("aeoáéíóúAEOÁÉÍÓÚ");
    const auto lower = [&](int i) { return juce::CharacterFunctions::toLowerCase(word[i]); };
    std::vector<bool> vowel(static_cast<std::size_t>(n), false);
    for (int i = 0; i < n; ++i) {
        bool v = vowels.containsChar(word[i]);
        // La u de "que", "gue" no suena.
        if (v && lower(i) == 'u' && i > 0 && i + 1 < n && (lower(i - 1) == 'q' || (lower(i - 1) == 'g' && (lower(i + 1) == 'e' || lower(i + 1) == 'i'))))
            v = false;
        if (lower(i) == 'y' && i == n - 1 && i > 0) v = true; // "muy", "hoy"
        vowel[static_cast<std::size_t>(i)] = v;
    }
    std::vector<int> starts{0};
    int previous = -1; // ultima vocal
    for (int i = 0; i < n; ++i) {
        if (!vowel[static_cast<std::size_t>(i)]) continue;
        if (previous >= 0) {
            const int consonants = i - previous - 1;
            if (consonants == 0) {
                if (strong.containsChar(word[i]) && strong.containsChar(word[previous])) starts.push_back(i); // hiato
            } else {
                int at = i - 1;
                if (consonants >= 2) {
                    const juce::String pair = juce::String::charToString(lower(i - 2)) + juce::String::charToString(lower(i - 1));
                    static const juce::StringArray together{"pr", "br", "tr", "dr", "cr", "kr", "gr", "fr", "pl", "bl",
                                                            "cl", "kl", "gl", "fl", "ch", "ll", "rr", "qu", "gu"};
                    if (together.contains(pair)) at = i - 2;
                }
                starts.push_back(at);
            }
        }
        previous = i;
    }
    return starts;
}

juce::String lyricsExport(const Snapshot& s, LyricExport format, bool result, bool latin, bool simple) {
    if (!s.lyrics || s.lyrics->lines.empty()) return {};
    result = result && s.result != nullptr;
    juce::String out;
    switch (format) {
        case LyricExport::txt:
            for (const auto& line : s.lyrics->lines) out << line.text() << "\n";
            break;
        case LyricExport::lrc:
            out << "[ti:" << s.songFile.getFileNameWithoutExtension() << "]\n";
            out << "[re:pipoTempoIA]\n";
            out << "[by:" << (result ? tx("tiempos del resultado a ") + bpmText(s.result->plan.targetBpm) + " BPM"
                                     : tx("tiempos de la canción original")) << "]\n";
            for (const auto& x : sung(s, result)) out << lrcTime(x.start) << x.words.joinIntoString(" ") << "\n";
            break;
        case LyricExport::srt: {
            const auto places = sung(s, result);
            for (std::size_t i = 0; i < places.size(); ++i) {
                double end = places[i].end;
                if (i + 1 < places.size() && places[i + 1].start > places[i].start) end = std::min(end, places[i + 1].start);
                out << static_cast<int>(i + 1) << "\n" << srtTime(places[i].start) << " --> " << srtTime(end) << "\n"
                    << places[i].words.joinIntoString(" ") << "\n\n";
            }
            break;
        }
        case LyricExport::chords: out = lyricChordSheet(s, result, latin, simple); break;
    }
    return out;
}

double dawBpm(const Snapshot& s, double bpm) { return bpm * s.metre.quartersPerBeat; }

std::vector<TempoMark> tempoMarks(const Snapshot& s) {
    std::vector<TempoMark> out;
    const double target = chosenBpm(s);
    if (!s.analysis || target <= 0) return out;
    const auto grid = shownGrid(s, target);
    const double quarters = s.metre.quartersPerBeat;
    const int usual = std::max(1, s.result ? s.result->plan.beatsPerBar : s.grid.beatsPerBar);
    // Donde puede cambiar algo: los tramos de la rejilla y los compases escritos en marcadores.
    std::vector<double> breaks;
    double beat = 0;
    for (const auto& segment : grid.segments()) breaks.push_back(beat), beat += segment.beats;
    std::vector<std::pair<std::pair<long long, long long>, int>> signs;
    for (const auto& e : s.sections) {
        if (e.sign == 0 || e.mode == 0 || e.metre) continue;
        const long long from = shownBar(s, e.fromBar), to = e.toEnd ? 1000000 : shownBar(s, e.toBar);
        signs.push_back({{from, to}, e.sign});
        breaks.push_back(grid.barStart(from));
        if (!e.toEnd) breaks.push_back(grid.barStart(to));
    }
    std::sort(breaks.begin(), breaks.end());
    for (double at : breaks) {
        TempoMark m;
        m.beat = at;
        const auto bar = grid.barAt(at);
        // Sin resultado, la rejilla prevista aun no lleva la entrada: se numera como la que la llevara.
        m.bar = s.result || at <= 0 ? bar.number : shownBar(s, bar.number);
        m.bpm = grid.bpmAt(at) * quarters;
        const int size = bar.beats;
        int sign = 0;
        for (const auto& [range, value] : signs)
            if (bar.number >= range.first && bar.number < range.second) sign = value;
        if (sign == static_cast<int>(pipo::Metre::sixEight)) m.numerator = 6, m.denominator = 8;
        else if (sign == static_cast<int>(pipo::Metre::threeFour)) m.numerator = 3, m.denominator = 4;
        else if (sign == static_cast<int>(pipo::Metre::fourFour)) m.numerator = 4, m.denominator = 4;
        else if (sign == static_cast<int>(pipo::Metre::twoFour)) m.numerator = 2, m.denominator = 4;
        else if (size == usual && s.metre.metre == pipo::Metre::sixEight) m.numerator = 6, m.denominator = 8;
        else if (size == usual && s.metre.metre == pipo::Metre::threeFour) m.numerator = 3, m.denominator = 4;
        else if (quarters > 1.25) m.numerator = size * 3, m.denominator = 8;
        else if (quarters < 0.75) m.numerator = size, m.denominator = 8;
        else m.numerator = size, m.denominator = 4;
        if (!out.empty() && out.back().bpm == m.bpm && out.back().numerator == m.numerator && out.back().denominator == m.denominator)
            continue;
        out.push_back(m);
    }
    return out;
}

juce::String tempoSummary(const std::vector<TempoMark>& marks) {
    juce::StringArray parts;
    for (std::size_t i = 0; i < marks.size(); ++i) {
        const auto& m = marks[i];
        juce::String text = tx("Compás ") + juce::String(m.bar) + ": " + bpmText(m.bpm);
        if (i > 0 && (m.numerator != marks[i - 1].numerator || m.denominator != marks[i - 1].denominator))
            text << " (" << m.numerator << "/" << m.denominator << ")";
        parts.add(text);
    }
    return parts.joinIntoString(tx(" · "));
}

double midiDriftMs(const std::vector<TempoMark>& marks) {
    double worst = 0;
    for (const auto& m : marks) {
        const double exact = 60.0e6 / m.bpm;
        worst = std::max(worst, std::abs(static_cast<double>(std::llround(exact)) / exact - 1) * 600.0 * 1000.0);
    }
    return worst;
}

juce::String tempoMapText(const Snapshot& s) {
    const auto marks = tempoMarks(s);
    juce::String out;
    out << s.songFile.getFileNameWithoutExtension() << "\n" << tx("Mapa de tempo (negras por minuto) para escribirlo en el DAW:") << "\n\n";
    for (const auto& m : marks)
        out << tx("  Compás ") << juce::String(m.bar).paddedLeft(' ', 4) << ":  " << bpmText(m.bpm).paddedLeft(' ', 7) << "   "
            << m.numerator << "/" << m.denominator << "\n";
    out << "\n" << tx("El audio por sí solo no cambia el tempo del proyecto: importa el MIDI o escribe estos valores.") << "\n";
    if (const double drift = midiDriftMs(marks); drift >= 1.0)
        out << tx("Aviso: en el MIDI puede desviarse hasta ") << juce::String(drift, 2) << " ms en 10 minutos.\n";
    return out;
}

double chosenBpm(const Snapshot& s) {
    if (s.result) return s.result->plan.targetBpm;
    if (s.settings.targetBpm > 0) return s.settings.targetBpm;
    return s.analysis ? Controller::suggestedBpm(*s.analysis) : 0;
}

bool writeMidi(const Snapshot& s, bool latin, const juce::File& file) {
    const double bpm = chosenBpm(s);
    if (!s.analysis || bpm <= 0) return false;
    constexpr int ppq = 960;
    const double q = s.metre.quartersPerBeat;
    juce::MidiMessageSequence track;
    {
        double lastBpm = 0;
        int numerator = 0, denominator = 0;
        for (const auto& mark : tempoMarks(s)) {
            const double tick = std::round(mark.beat * q * ppq);
            if (mark.bpm != lastBpm)
                track.addEvent(juce::MidiMessage::tempoMetaEvent(static_cast<int>(std::llround(60.0e6 / mark.bpm))), tick);
            if (mark.numerator != numerator || mark.denominator != denominator)
                track.addEvent(juce::MidiMessage::timeSignatureMetaEvent(mark.numerator, mark.denominator), tick);
            lastBpm = mark.bpm;
            numerator = mark.numerator;
            denominator = mark.denominator;
        }
    }
    const Naming names(latin, shownKey(s), s.harmony && s.harmony->minor);
    for (const auto& p : placed(s))
        track.addEvent(juce::MidiMessage::textMetaEvent(6, names.chord(p.chord)), std::round(p.beat * q * ppq));
    // Letra como eventos de letra, palabra a palabra. Lo que no tiene hora propia va con la palabra anterior.
    const auto ticks = [&](double time) {
        const double beat = s.result ? s.result->grid.beat(time)
                                     : s.beats->analysis.map.beatAt(time) - s.grid.firstBeat + s.grid.leadBeats;
        return std::round(std::max(0.0, beat) * q * ppq);
    };
    if (s.beats)
        for (const auto& x : sung(s, s.result != nullptr)) {
            juce::String text;
            double at = x.start;
            for (int i = 0; i < x.words.size(); ++i) {
                const double start = x.times[static_cast<std::size_t>(i)].first;
                if (start >= 0 && text.isNotEmpty()) {
                    track.addEvent(juce::MidiMessage::textMetaEvent(5, text), ticks(at));
                    text.clear();
                }
                if (start >= 0) at = std::max(at, start);
                text << x.words[i] << " ";
            }
            if (text.isNotEmpty()) track.addEvent(juce::MidiMessage::textMetaEvent(5, text), ticks(at));
        }
    const double end = s.result ? s.result->grid.beat(s.result->audio->duration()) * q * ppq : track.getEndTime();
    track.addEvent(juce::MidiMessage::endOfTrack(), std::max(end, track.getEndTime()));
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(ppq);
    midi.addTrack(track);
    juce::MemoryOutputStream data;
    return midi.writeTo(data) && file.replaceWithData(data.getData(), data.getDataSize());
}

juce::String chordSheet(const Snapshot& s, bool latin) {
    const double bpm = chosenBpm(s);
    if (!s.analysis || bpm <= 0) return {};
    const Naming names(latin, shownKey(s), s.harmony && s.harmony->minor);
    juce::String out;
    out << s.songFile.getFileNameWithoutExtension() << "\n";
    if (shownKey(s) >= 0) out << "Tono: " << names.key(shownKey(s), s.harmony->minor) << "\n";
    out << tx("Compás: ") << pipo::metreName(s.metre.metre) << "\nTempo: " << bpmText(dawBpm(s, bpm)) << " negras por minuto\n";
    if (const auto marks = tempoMarks(s); marks.size() > 1) out << "Mapa de tempo: " << tempoSummary(marks) << "\n";
    out << "\n";
    const auto chords = placed(s);
    if (chords.empty()) return out + "Sin acordes detectados.\n";
    const auto grid = shownGrid(s, bpm);
    const long long bars = grid.barAt(chords.back().beat).number;
    std::size_t next = 0;
    juce::String sounding = tx("–");
    for (long long bar = 0; bar < bars; ++bar) {
        juce::StringArray line;
        const double from = grid.barStart(bar + 1), to = grid.barStart(bar + 2);
        // Un cambio pegado a la linea de compas cuenta en ese compas.
        if (next >= chords.size() || chords[next].beat > from + 0.25) line.add(sounding);
        while (next < chords.size() && chords[next].beat < to - 0.25) {
            sounding = names.chord(chords[next++].chord);
            line.add(sounding);
        }
        const long long number = s.result ? bar + 1 : shownBar(s, bar + 1);
        out << juce::String(number).paddedLeft(' ', 4) << " | " << line.joinIntoString("  ") << "\n";
    }
    return out;
}

} // namespace pipoapp
