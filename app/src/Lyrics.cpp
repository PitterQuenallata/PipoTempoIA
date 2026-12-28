#include "Lyrics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "Text.h"

namespace pipoapp {
namespace {

constexpr int kMaxLines = 2000, kMaxWords = 20000;

juce::StringArray tokens(const juce::String& text) {
    auto out = juce::StringArray::fromTokens(text, " \t\r\n\xc2\xa0", "");
    out.removeEmptyStrings();
    return out;
}

// Parecido 0..1 entre dos palabras ya normalizadas (distancia de edicion).
double similarity(const juce::String& a, const juce::String& b) {
    const int n = a.length(), m = b.length();
    if (n == 0 || m == 0) return 0;
    if (a == b) return 1;
    std::vector<int> row(static_cast<std::size_t>(m) + 1);
    for (int j = 0; j <= m; ++j) row[static_cast<std::size_t>(j)] = j;
    for (int i = 1; i <= n; ++i) {
        int diagonal = row[0];
        row[0] = i;
        for (int j = 1; j <= m; ++j) {
            const auto k = static_cast<std::size_t>(j);
            const int above = row[k];
            row[k] = std::min({above + 1, row[k - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return 1.0 - static_cast<double>(row[static_cast<std::size_t>(m)]) / std::max(n, m);
}

// Alineado global de dos secuencias de palabras. Devuelve, por cada palabra de `text`, la de `heard`
// que le corresponde (o -1). Saltarse palabras oidas es casi gratis: la letra puede traer menos.
std::vector<int> align(const std::vector<juce::String>& text, const std::vector<juce::String>& heard) {
    const auto n = text.size(), m = heard.size();
    std::vector<int> match(n, -1);
    if (n == 0 || m == 0) return match;
    constexpr float kSkipHeard = -0.05f, kSkipText = -0.6f;
    std::vector<float> previous(m + 1), current(m + 1);
    std::vector<std::uint8_t> from((n + 1) * (m + 1), 0); // 0 diagonal, 1 salta texto, 2 salta oido
    for (std::size_t j = 0; j <= m; ++j) previous[j] = kSkipHeard * static_cast<float>(j), from[j] = 2;
    for (std::size_t i = 1; i <= n; ++i) {
        current[0] = kSkipText * static_cast<float>(i);
        from[i * (m + 1)] = 1;
        for (std::size_t j = 1; j <= m; ++j) {
            const double s = similarity(text[i - 1], heard[j - 1]);
            const int length = text[i - 1].length();
            // Las palabras cortas ("de", "la") valen poco: casan con cualquier cosa.
            const float pair = s >= 0.999 ? (length > 2 ? 2.0f : 1.0f) : s >= 0.6 ? 1.0f : -0.6f; // una palabra cambiada ocupa el sitio de la oida
            float best = previous[j - 1] + pair;
            std::uint8_t way = 0;
            if (previous[j] + kSkipText > best) best = previous[j] + kSkipText, way = 1;
            if (current[j - 1] + kSkipHeard > best) best = current[j - 1] + kSkipHeard, way = 2;
            current[j] = best;
            from[i * (m + 1) + j] = way;
        }
        previous.swap(current);
    }
    for (std::size_t i = n, j = m; i > 0;) {
        const auto way = from[i * (m + 1) + j];
        if (way == 0 && j > 0) match[--i] = static_cast<int>(--j);
        else if (way == 1 || j == 0) --i;
        else --j;
    }
    return match;
}

// Inicio y fin de la linea a partir de sus palabras con tiempo.
void fitLine(LyricLine& line) {
    line.start = line.end = -1;
    for (const auto& w : line.words) {
        if (!w.timed()) continue;
        if (line.start < 0 || w.start < line.start) line.start = w.start;
        line.end = std::max(line.end, w.end);
    }
}

// Tiene pinta de acorde: Do, Sol7, Lam, F#m, Bb...
bool chordToken(const juce::String& raw) {
    auto t = raw.trimCharactersAtStart("([|-").trimCharactersAtEnd(")]|-,.");
    if (t.isEmpty()) return true;
    static const char* const roots[] = {"Do", "Re", "Mi", "Fa", "Sol", "La", "Si", "A", "B", "C", "D", "E", "F", "G"};
    for (const auto* root : roots) {
        if (!t.startsWith(root)) continue;
        auto rest = t.substring(juce::String(root).length()).upToFirstOccurrenceOf("/", false, false);
        if (rest.startsWithChar('#') || rest.startsWithChar('b') || rest.startsWith(tx("♯")) || rest.startsWith(tx("♭")))
            rest = rest.substring(1);
        static const char* const suffixes[] = {"", "m", "7", "m7", "maj7", "dim", "sus4", "sus2", "sus", "aug", "add9", "9", "6"};
        for (const auto* s : suffixes)
            if (rest == s) return true;
    }
    return false;
}

// "Coro:", "[Verso 2]", "Puente (x2)": no se canta.
bool sectionHeader(const juce::String& line) {
    if (line.startsWithChar('[') && line.endsWithChar(']')) return true;
    const auto words = tokens(line.upToFirstOccurrenceOf("(", false, false));
    if (words.isEmpty() || words.size() > 3) return false;
    static const juce::StringArray names{"coro", "estribillo", "verso", "estrofa", "puente", "intro", "precoro",
                                         "pre", "final", "outro", "interludio", "instrumental", "solo"};
    if (!names.contains(foldWord(words[0]))) return false;
    for (int i = 1; i < words.size(); ++i) {
        const auto w = foldWord(words[i]);
        if (!(names.contains(w) || w.containsOnly("0123456789ivx"))) return false;
    }
    return line.containsChar(':') || words.size() > 1 || line.containsChar('(') || line == line.toUpperCase();
}

bool noVoiceMark(const juce::String& w) {
    return w.containsChar('[') || w.containsChar(']') || w.containsChar('*') || foldWord(w).isEmpty();
}

bool inventedPhrase(const HeardSegment& segment) {
    juce::String all;
    for (const auto& w : segment.words) all << foldWord(w.text) << " ";
    // Creditos y despedidas de videos que Whisper "oye" en los instrumentales.
    static const char* const phrases[] = {"amara org", "subtitulos realizados", "subtitulos por", "subtitulado por",
                                          "gracias por ver", "suscribete", "suscribanse", "thanks for watching",
                                          "subtitles by", "like y suscribe", "proximo video"};
    for (const auto* p : phrases)
        if (all.contains(p)) return true;
    return false;
}

std::vector<HeardSegment> dropEmpty(std::vector<HeardSegment> s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](const HeardSegment& x) { return x.words.empty(); }), s.end());
    return s;
}

} // namespace

juce::String LyricLine::text() const {
    juce::String out;
    for (const auto& w : words) out << (out.isEmpty() ? "" : " ") << w.text;
    return out;
}

juce::String foldWord(const juce::String& word) {
    static const juce::String accented = tx("áàäâãéèëêíìïîóòöôõúùüûç"), plain("aaaaaeeeeiiiiooooouuuuc");
    juce::String out;
    const auto lower = word.toLowerCase(); // vivo mientras se recorre
    for (auto p = lower.getCharPointer(); !p.isEmpty();) {
        auto c = p.getAndAdvance();
        if (c >= 0xc0 && c < 0xde && c != 0xd7) c += 32; // toLowerCase no siempre baja las acentuadas
        if (const int i = accented.indexOfChar(c); i >= 0) c = plain[i];
        if (juce::CharacterFunctions::isLetterOrDigit(c) || c == 0xf1) out << juce::String::charToString(c);
    }
    return out;
}

// Un grupo de 1 a 8 palabras repetido sin parar es un bucle del modelo. Un estribillo que de verdad
// se repite tiene duracion normal, asi que solo se recorta lo implausible o lo que se repite muchisimo.
std::vector<HeardSegment> removeLoops(std::vector<HeardSegment> segments, std::vector<HeardSegment>* repeated) {
    struct Ref {
        std::size_t segment, word;
        juce::String text;
    };
    std::vector<Ref> all;
    for (std::size_t s = 0; s < segments.size(); ++s)
        for (std::size_t w = 0; w < segments[s].words.size(); ++w)
            all.push_back({s, w, foldWord(segments[s].words[w].text)});
    const auto at = [&](std::size_t i) -> Word& { return segments[all[i].segment].words[all[i].word]; };
    std::vector<bool> drop(all.size(), false);
    for (std::size_t i = 0; i < all.size();) {
        std::size_t next = i + 1;
        for (std::size_t n = 1; n <= 16 && i + 2 * n <= all.size(); ++n) { // un verso entero cabe en 16
            std::size_t count = 1;
            const auto same = [&](std::size_t k) {
                for (std::size_t j = 0; j < n; ++j)
                    if (all[i + k * n + j].text != all[i + j].text) return false;
                return true;
            };
            while (i + (count + 1) * n <= all.size() && same(count)) ++count;
            if (count < 4) continue;
            const auto words = count * n;
            double seconds = 0, confidence = 0;
            for (std::size_t k = i; k < i + words; ++k)
                seconds += std::max(0.0, at(k).end - at(k).start), confidence += at(k).confidence;
            const bool implausible = seconds / static_cast<double>(words) < 0.12 || confidence / static_cast<double>(words) < 0.35;
            if (!implausible && count < 10) continue;
            const std::size_t keep = implausible ? 2 : 4;
            for (std::size_t k = i + keep * n; k < i + words; ++k) drop[k] = true;
            if (!implausible)
                for (std::size_t k = i; k < i + keep * n; ++k) at(k).confidence = std::min(at(k).confidence, 0.4f);
            next = i + words;
            break;
        }
        i = next;
    }
    if (repeated != nullptr)
        for (std::size_t i = 0, last = segments.size(); i < all.size(); ++i) {
            if (!drop[i]) continue;
            if (all[i].segment != last || (i > 0 && !drop[i - 1])) repeated->push_back({}), last = all[i].segment;
            repeated->back().words.push_back(at(i));
        }
    for (std::size_t i = all.size(); i-- > 0;)
        if (drop[i]) {
            auto& words = segments[all[i].segment].words;
            words.erase(words.begin() + static_cast<std::ptrdiff_t>(all[i].word));
        }
    return dropEmpty(std::move(segments));
}

std::vector<HeardSegment> cleanSegments(std::vector<HeardSegment> segments, const std::vector<float>& mono, double rate,
                                        std::vector<HeardSegment>* repeated) {
    // Nivel de referencia: percentil 95 de la energia en ventanas de 50 ms.
    const auto window = static_cast<std::size_t>(std::max(1.0, rate * 0.05));
    const auto rms = [&](std::size_t from, std::size_t to) {
        double sum = 0;
        for (auto i = from; i < to; ++i) sum += static_cast<double>(mono[i]) * mono[i];
        return to > from ? std::sqrt(sum / static_cast<double>(to - from)) : 0.0;
    };
    double floor = 0;
    if (!mono.empty() && rate > 0) {
        std::vector<double> levels;
        for (std::size_t i = 0; i + window <= mono.size(); i += window) levels.push_back(rms(i, i + window));
        if (!levels.empty()) {
            const auto k = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() * 95 / 100);
            std::nth_element(levels.begin(), k, levels.end());
            floor = std::max(0.003, *k * 0.03); // unos 30 dB por debajo de lo fuerte
        }
    }
    const double duration = rate > 0 && !mono.empty() ? static_cast<double>(mono.size()) / rate : 0;
    for (auto& s : segments) {
        if (inventedPhrase(s)) {
            s.words.clear();
            continue;
        }
        double confidence = 0;
        for (const auto& w : s.words) confidence += w.confidence;
        if (!s.words.empty() && s.noSpeech > 0.6f && confidence / static_cast<double>(s.words.size()) < 0.4) {
            s.words.clear();
            continue;
        }
        s.words.erase(std::remove_if(s.words.begin(), s.words.end(),
                                     [&](const Word& w) {
                                         if (noVoiceMark(w.text) || w.text.containsChar(juce::juce_wchar(0x266a))) return true;
                                         if (duration <= 0 || !w.timed()) return false;
                                         if (w.start >= duration) return true; // mas alla del final
                                         const auto from = static_cast<std::size_t>(std::max(0.0, w.start - 0.15) * rate);
                                         const auto to = std::min(mono.size(), static_cast<std::size_t>((std::max(w.end, w.start) + 0.25) * rate));
                                         double loudest = 0;
                                         for (auto i = from; i < to; i += window) loudest = std::max(loudest, rms(i, std::min(to, i + window)));
                                         return loudest < floor;
                                     }),
                      s.words.end());
    }
    segments = removeLoops(dropEmpty(std::move(segments)), repeated);
    // Nadie canta mas de ocho palabras por segundo: seis seguidas amontonadas (aunque vengan en tramos
    // distintos) son texto inventado, tipico de un final instrumental.
    std::vector<Word*> order;
    for (auto& s : segments)
        for (auto& w : s.words) order.push_back(&w);
    std::vector<bool> piled(order.size(), false);
    for (std::size_t i = 0; i + 5 < order.size(); ++i)
        if (order[i]->timed() && order[i + 5]->timed() && order[i + 5]->start - order[i]->start < 0.6)
            std::fill(piled.begin() + static_cast<std::ptrdiff_t>(i), piled.begin() + static_cast<std::ptrdiff_t>(i + 6), true);
    std::size_t k = 0;
    for (auto& s : segments) {
        std::vector<Word> kept;
        HeardSegment out;
        for (const auto& w : s.words) {
            if (!piled[k++]) kept.push_back(w);
            else out.words.push_back(w);
        }
        if (repeated != nullptr && !out.words.empty()) repeated->push_back(std::move(out));
        s.words = std::move(kept);
    }
    segments = dropEmpty(std::move(segments));
    // Tiempos dentro del audio, en orden y con duracion.
    double last = 0;
    for (auto& s : segments)
        for (auto& w : s.words) {
            if (!w.timed()) continue;
            w.start = std::max(w.start, last);
            w.end = std::max(w.end, w.start + 0.05);
            if (duration > 0) w.start = std::min(w.start, duration), w.end = std::min(w.end, duration);
            last = w.start;
        }
    return segments;
}

std::vector<LyricLine> hiddenLines(const std::vector<HeardSegment>& repeated) {
    std::vector<LyricLine> out;
    for (auto& line : linesFrom(repeated).lines) {
        for (auto& w : line.words) w.confidence = std::min(w.confidence, 0.4f); // para revisarlas
        // Copias apiladas en el mismo instante: basta con una.
        if (std::any_of(out.begin(), out.end(), [&](const LyricLine& o) { return o.text() == line.text() && std::abs(o.start - line.start) < 0.3; }))
            continue;
        out.push_back(std::move(line));
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.start < b.start; });
    return out;
}

bool restoreHidden(Lyrics& lyrics) {
    if (lyrics.hidden.empty()) return false;
    for (auto& line : lyrics.hidden) {
        auto at = lyrics.lines.end();
        for (auto it = lyrics.lines.begin(); it != lyrics.lines.end(); ++it)
            if (it->timed() && line.timed() && it->start > line.start) {
                at = it;
                break;
            }
        lyrics.lines.insert(at, std::move(line));
    }
    lyrics.hidden.clear();
    return true;
}

// Una linea por tramo, partiendo donde se respira o empieza otra frase.
Lyrics linesFrom(const std::vector<HeardSegment>& segments) {
    Lyrics out;
    const auto endsPhrase = [](const juce::String& w) { return w.isNotEmpty() && juce::String(".?!;:").containsChar(w.getLastCharacter()); };
    for (const auto& s : segments) {
        LyricLine line;
        int letters = 0;
        const auto close = [&] {
            if (line.words.empty()) return;
            fitLine(line);
            out.lines.push_back(std::move(line));
            line = {};
            letters = 0;
        };
        for (const auto& w : s.words) {
            if (!line.words.empty()) {
                const auto& last = line.words.back();
                const bool capital = juce::CharacterFunctions::isUpperCase(w.text.trimCharactersAtStart(tx("¿¡\"(«"))[0]);
                const bool pause = w.timed() && last.timed() && w.start - last.end > 1.0;
                if (pause || letters + w.text.length() > 46 || (endsPhrase(last.text) && line.words.size() >= 2) ||
                    (capital && line.words.size() >= 3 && (last.text.endsWithChar(',') || letters > 24)))
                    close();
            }
            letters += w.text.length() + 1;
            line.words.push_back(w);
            out.heard.push_back(w);
        }
        close();
    }
    return out;
}

Lyrics alignLyrics(const juce::String& pasted, const std::vector<Word>& heard) {
    Lyrics out;
    out.heard = heard;
    int total = 0;
    for (const auto& raw : juce::StringArray::fromLines(pasted)) {
        const auto text = raw.trim();
        if (text.isEmpty() || sectionHeader(text)) continue;
        const auto words = tokens(text);
        if (std::all_of(words.begin(), words.end(), chordToken) && !(words.size() == 1 && words[0].length() > 3)) continue;
        LyricLine line;
        for (const auto& w : words)
            if (total < kMaxWords) line.words.push_back({w, -1, -1, 1}), ++total;
        if (!line.words.empty() && static_cast<int>(out.lines.size()) < kMaxLines) out.lines.push_back(std::move(line));
    }
    std::vector<juce::String> a, b;
    std::vector<Word*> target;
    for (auto& line : out.lines)
        for (auto& w : line.words)
            if (foldWord(w.text).isNotEmpty()) a.push_back(foldWord(w.text)), target.push_back(&w);
    for (const auto& w : heard) b.push_back(foldWord(w.text));
    const auto match = align(a, b);

    std::size_t k = 0;
    double last = 0;
    for (auto& line : out.lines) {
        std::vector<std::pair<Word*, const Word*>> pairs;
        int good = 0, strong = 0, count = 0;
        for (auto& w : line.words) {
            if (foldWord(w.text).isEmpty()) continue;
            ++count;
            const int j = match[k++];
            if (j < 0 || !heard[static_cast<std::size_t>(j)].timed()) continue;
            const double s = similarity(a[k - 1], b[static_cast<std::size_t>(j)]);
            if (s >= 0.6) ++good, strong += s >= 0.999 && a[k - 1].length() > 2 ? 2 : 1;
            pairs.push_back({&w, &heard[static_cast<std::size_t>(j)]});
        }
        // Para fiarse de una linea tiene que casar al menos la mitad, y algo mas que un "de" o un "la".
        if (count == 0 || good * 2 < count || (strong < 2 && !(count == 1 && good == 1))) continue;
        // Palabras sueltas que caen lejos del resto (otra repeticion del coro) no cuentan.
        std::vector<std::vector<std::pair<Word*, const Word*>>> groups(1);
        for (const auto& p : pairs) {
            if (!groups.back().empty() && p.second->start - groups.back().back().second->end > 6.0) groups.emplace_back();
            groups.back().push_back(p);
        }
        const auto& best = *std::max_element(groups.begin(), groups.end(),
                                             [](const auto& x, const auto& y) { return x.size() < y.size(); });
        for (const auto& [word, source] : best) {
            if (source->start < last) continue;
            word->start = source->start;
            word->end = source->end;
            word->confidence = similarity(foldWord(word->text), foldWord(source->text)) >= 0.6 ? 1.0f : 0.3f;
        }
        fitLine(line);
        if (line.timed()) last = line.start;
    }
    return out;
}

int untimedLines(const Lyrics& l) {
    return static_cast<int>(std::count_if(l.lines.begin(), l.lines.end(), [](const LyricLine& x) { return !x.timed(); }));
}

static bool valid(const Lyrics& l, int line) { return line >= 0 && line < static_cast<int>(l.lines.size()); }

bool setLineText(Lyrics& l, int index, const juce::String& text) {
    if (!valid(l, index)) return false;
    const auto words = tokens(text);
    if (words.isEmpty()) return removeLine(l, index);
    auto& line = l.lines[static_cast<std::size_t>(index)];
    if (words.joinIntoString(" ") == line.text()) return false;
    std::vector<juce::String> a, b;
    for (const auto& w : words) a.push_back(foldWord(w));
    for (const auto& w : line.words) b.push_back(foldWord(w.text));
    const auto match = align(a, b);
    std::vector<Word> made;
    for (int i = 0; i < words.size(); ++i) {
        Word w{words[i], -1, -1, 1};
        if (const int j = match[static_cast<std::size_t>(i)]; j >= 0)
            w.start = line.words[static_cast<std::size_t>(j)].start, w.end = line.words[static_cast<std::size_t>(j)].end;
        made.push_back(w);
    }
    const double start = line.start, end = line.end; // el tiempo de la linea no cambia al corregir el texto
    line.words = std::move(made);
    line.start = start;
    line.end = end;
    return true;
}

bool splitLine(Lyrics& l, int index, int at) {
    if (!valid(l, index)) return false;
    auto& line = l.lines[static_cast<std::size_t>(index)];
    if (at <= 0 || at >= static_cast<int>(line.words.size())) return false;
    LyricLine second;
    second.words.assign(line.words.begin() + at, line.words.end());
    line.words.erase(line.words.begin() + at, line.words.end());
    const double start = line.start;
    fitLine(second);
    fitLine(line);
    if (line.start < 0) line.start = start; // un tiempo puesto a mano se queda en la primera
    l.lines.insert(l.lines.begin() + index + 1, std::move(second));
    return true;
}

bool joinWithNext(Lyrics& l, int index) {
    if (!valid(l, index) || !valid(l, index + 1)) return false;
    auto& a = l.lines[static_cast<std::size_t>(index)];
    const auto& b = l.lines[static_cast<std::size_t>(index + 1)];
    a.words.insert(a.words.end(), b.words.begin(), b.words.end());
    if (a.start < 0) a.start = b.start;
    a.end = std::max(a.end, b.end);
    l.lines.erase(l.lines.begin() + index + 1);
    return true;
}

bool removeLine(Lyrics& l, int index) {
    if (!valid(l, index)) return false;
    l.lines.erase(l.lines.begin() + index);
    return true;
}

bool shiftLines(Lyrics& l, int index, double seconds) {
    if (index >= 0 && !valid(l, index)) return false;
    // Se mueve el bloque entero: nada puede quedar antes del principio.
    double earliest = std::numeric_limits<double>::max();
    const auto each = [&](auto&& f) {
        for (int i = 0; i < static_cast<int>(l.lines.size()); ++i)
            if (index < 0 || i == index) f(l.lines[static_cast<std::size_t>(i)]);
    };
    each([&](const LyricLine& line) {
        if (line.timed()) earliest = std::min(earliest, line.start);
    });
    if (earliest == std::numeric_limits<double>::max()) return false;
    seconds = std::max(seconds, -earliest);
    if (std::abs(seconds) < 1e-9) return false;
    const auto move = [seconds](double& t) {
        if (t >= 0) t = std::max(0.0, t + seconds);
    };
    each([&](LyricLine& line) {
        move(line.start);
        move(line.end);
        for (auto& w : line.words) move(w.start), move(w.end);
    });
    return true;
}

bool setLineStart(Lyrics& l, int index, double time) {
    if (!valid(l, index) || !(time >= 0)) return false;
    auto& line = l.lines[static_cast<std::size_t>(index)];
    if (line.timed()) return shiftLines(l, index, time - line.start);
    line.start = time;
    line.end = -1;
    return true;
}

double lineEnd(const Lyrics& l, int index) {
    const auto& line = l.lines[static_cast<std::size_t>(index)];
    if (!line.timed()) return -1;
    double next = std::numeric_limits<double>::max();
    for (const auto& other : l.lines)
        if (other.start > line.start + 0.01) next = std::min(next, other.start);
    if (line.end > line.start) return std::min(line.end, std::max(next, line.start + 0.05));
    return std::min(line.start + 6.0, next);
}

// --- Estado ---

namespace {
void wordToXml(juce::XmlElement& parent, const Word& w) {
    auto* e = parent.createNewChildElement("w");
    e->setAttribute("t", w.text);
    if (w.timed()) {
        e->setAttribute("a", juce::String(w.start, 3));
        e->setAttribute("b", juce::String(w.end, 3));
    }
    if (w.confidence < 1) e->setAttribute("p", juce::String(w.confidence, 2));
}

double timeValue(const juce::XmlElement& e, const char* name) {
    const double v = e.getDoubleAttribute(name, -1);
    return std::isfinite(v) && v >= 0 && v < 1.0e6 ? v : -1;
}

std::vector<Word> wordsFromXml(const juce::XmlElement& parent) {
    std::vector<Word> out;
    for (const auto* e : parent.getChildWithTagNameIterator("w")) {
        Word w{e->getStringAttribute("t"), timeValue(*e, "a"), timeValue(*e, "b"),
               static_cast<float>(juce::jlimit(0.0, 1.0, e->getDoubleAttribute("p", 1.0)))};
        if (w.text.isNotEmpty() && static_cast<int>(out.size()) < kMaxWords) out.push_back(w);
    }
    return out;
}
} // namespace

void lyricsToXml(juce::XmlElement& parent, const Lyrics& l) {
    if (l.empty()) return;
    auto* root = parent.createNewChildElement("lyrics");
    for (const auto& line : l.lines) {
        auto* e = root->createNewChildElement("line");
        if (line.timed()) e->setAttribute("a", juce::String(line.start, 3));
        if (line.end >= 0) e->setAttribute("b", juce::String(line.end, 3));
        for (const auto& w : line.words) wordToXml(*e, w);
    }
    for (const auto& line : l.hidden) {
        auto* e = root->createNewChildElement("hidden");
        if (line.timed()) e->setAttribute("a", juce::String(line.start, 3));
        if (line.end >= 0) e->setAttribute("b", juce::String(line.end, 3));
        for (const auto& w : line.words) wordToXml(*e, w);
    }
    auto* heard = root->createNewChildElement("heard");
    for (const auto& w : l.heard) wordToXml(*heard, w);
}

Lyrics lyricsFromXml(const juce::XmlElement& parent) {
    Lyrics out;
    const auto* root = parent.getChildByName("lyrics");
    if (root == nullptr) return out;
    for (const auto* e : root->getChildWithTagNameIterator("line")) {
        LyricLine line{wordsFromXml(*e), timeValue(*e, "a"), timeValue(*e, "b")};
        if (!line.words.empty() && static_cast<int>(out.lines.size()) < kMaxLines) out.lines.push_back(std::move(line));
    }
    for (const auto* e : root->getChildWithTagNameIterator("hidden")) {
        LyricLine line{wordsFromXml(*e), timeValue(*e, "a"), timeValue(*e, "b")};
        if (!line.words.empty() && static_cast<int>(out.hidden.size()) < kMaxLines) out.hidden.push_back(std::move(line));
    }
    if (const auto* heard = root->getChildByName("heard")) out.heard = wordsFromXml(*heard);
    return out;
}

} // namespace pipoapp
