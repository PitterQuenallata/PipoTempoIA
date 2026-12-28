// Letra de la cancion: datos, limpieza de lo transcrito, alineado del texto pegado y ediciones.
// Los tiempos son segundos del audio ORIGINAL; -1 significa "sin tiempo" (nunca se inventa uno).
#pragma once
#include <juce_core/juce_core.h>

#include <vector>

namespace pipoapp {

constexpr float kLowConfidence = 0.5f; // por debajo, la palabra se marca como dudosa

struct Word {
    juce::String text;
    double start = -1, end = -1;
    float confidence = 1;
    bool timed() const { return start >= 0; }
    bool doubtful() const { return confidence < kLowConfidence; }
    bool operator==(const Word&) const = default;
};

struct LyricLine {
    std::vector<Word> words;
    double start = -1, end = -1;
    bool timed() const { return start >= 0; }
    juce::String text() const;
    bool operator==(const LyricLine&) const = default;
};

struct Lyrics {
    std::vector<LyricLine> lines;
    std::vector<Word> heard; // lo que oyo la IA: con ello se alinea la letra pegada
    std::vector<LyricLine> hidden; // lineas quitadas por parecer repetidas; se pueden recuperar
    bool empty() const { return lines.empty() && heard.empty() && hidden.empty(); }
    bool operator==(const Lyrics&) const = default;
};

// Un tramo tal como lo devuelve el transcriptor.
struct HeardSegment {
    std::vector<Word> words;
    float noSpeech = 0; // probabilidad de que no haya voz
};

// Minusculas, sin acentos ni signos: para comparar palabras.
juce::String foldWord(const juce::String& word);

// Quita marcas sin voz, frases inventadas conocidas, palabras sobre silencio y bucles de repeticion.
// `mono` puede estar vacio: entonces no se mira la energia.
// `repeated` (si se pide) recibe lo quitado por repetido, por tramos.
std::vector<HeardSegment> cleanSegments(std::vector<HeardSegment> segments, const std::vector<float>& mono, double rate,
                                        std::vector<HeardSegment>* repeated = nullptr);
std::vector<HeardSegment> removeLoops(std::vector<HeardSegment> segments, std::vector<HeardSegment>* repeated = nullptr);
// Lineas cantables a partir de los tramos.
Lyrics linesFrom(const std::vector<HeardSegment>& segments);
// Lo quitado, como lineas (con las palabras marcadas como dudosas).
std::vector<LyricLine> hiddenLines(const std::vector<HeardSegment>& repeated);
bool restoreHidden(Lyrics& lyrics); // las devuelve a su sitio por tiempo
// La letra correcta (pegada) con los tiempos de lo oido. Las lineas que no casan quedan sin tiempo.
Lyrics alignLyrics(const juce::String& pasted, const std::vector<Word>& heard);
int untimedLines(const Lyrics& lyrics);

// Ediciones. Devuelven false si no cambian nada.
bool setLineText(Lyrics& lyrics, int line, const juce::String& text);
bool splitLine(Lyrics& lyrics, int line, int firstWordOfSecond);
bool joinWithNext(Lyrics& lyrics, int line);
bool removeLine(Lyrics& lyrics, int line);
bool shiftLines(Lyrics& lyrics, int line, double seconds); // line < 0: toda la letra
bool setLineStart(Lyrics& lyrics, int line, double time);  // tiempo dado por la persona

// Fin de una linea para mostrarla y exportarla: el suyo, o hasta la siguiente (como mucho 6 s).
double lineEnd(const Lyrics& lyrics, int line);

void lyricsToXml(juce::XmlElement& parent, const Lyrics& lyrics);
Lyrics lyricsFromXml(const juce::XmlElement& parent); // vacia si el estado no tiene letra

} // namespace pipoapp
