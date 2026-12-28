// Ediciones no destructivas: correcciones de beats sobre el original y recortes sobre el resultado.
#pragma once
#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

#include "BarEdit.h"

#include "pipo/BarFix.h"
#include "pipo/Conformer.h"

namespace pipoapp {

// Marcador puesto por el usuario: fijo, el mapa lo respeta exactamente.
struct Anchor {
    double time = 0;    // segundos del original
    double origin = -1; // marcador automatico al que sustituye; -1: anadido
    bool operator==(const Anchor&) const = default;
};

// Audio jalado a la rejilla: el golpe del original en `at` suena en la linea de rejilla. `line` es el
// instante del original que caia en esa linea al hacerlo (la identifica aunque cambien los pulsos).
struct FlexPin {
    double at = 0, line = 0;
    double unit = 1;     // alcance a cada lado, en pulsos
    bool snapped = true; // false: colocado libre, entre lineas
    bool operator==(const FlexPin&) const = default;
};

struct BeatEdits {
    std::vector<Anchor> anchors;  // ordenados
    std::vector<double> removed;  // marcadores automaticos quitados (su instante)
    double one = -1;              // marcador elegido como "tiempo 1"; -1: automatico
    std::vector<BarEdit> bars;    // correcciones por compases, en el orden en que se hicieron
    std::vector<FlexPin> flex;    // audio jalado a la rejilla (no cambia los pulsos detectados)
    bool empty() const { return anchors.empty() && removed.empty() && one < 0 && bars.empty() && flex.empty(); }
    bool operator==(const BeatEdits&) const = default;
};

// Mapa resultante. `key[i]`: instante del marcador automatico (-1 si es del usuario);
// `anchor[i]`: indice en BeatEdits::anchors, o -1.
struct EditedBeats {
    pipo::Analysis analysis;
    std::vector<double> key;
    std::vector<int> anchor;
    std::vector<int> barStarts; // primer pulso de cada compas (si se completan compases)
    std::vector<char> placed;   // pulsos colocados a mano por compases (puede estar vacio)
    int indexNear(double time) const; // beat del mapa mas cercano
};

// Sin correcciones devuelve el analisis tal cual. Lanza pipo::Error si quedan muy pocos beats.
EditedBeats applyBeatEdits(const pipo::Analysis& detected, const BeatEdits& edits);

// Recortes sobre el resultado. `from` y `to` en beats del resultado, sobre lo que se veia al hacerlos.
struct ClipOp {
    enum class Type { trim, remove, silence, gain, fadeIn, fadeOut };
    Type type = Type::remove;
    double from = 0, to = 0, gainDb = 0;
    bool operator==(const ClipOp&) const = default;
};

// Correspondencia entre el tiempo del resultado sin recortes (base) y el editado, en segundos.
struct Timeline {
    struct Segment {
        double edited = 0, base = 0, length = 0;
    };
    std::vector<Segment> segments; // vacio: identidad
    double toEdited(double base) const noexcept;
    double toBase(double edited) const noexcept;
    // `pieces` (en pulsos): compases completados y compas de cuenta, antes de los recortes.
    // `edited` (si se pide) recibe el mapa de tempo que queda.
    static Timeline build(const std::vector<ClipOp>& ops, const pipo::TimeGrid& grid, double duration,
                          const std::vector<pipo::Piece>& pieces = {}, pipo::TimeGrid* edited = nullptr);
    static Timeline build(const std::vector<ClipOp>& ops, double bpm, double duration,
                          const std::vector<pipo::Piece>& pieces = {}) {
        return build(ops, pipo::TimeGrid::constant(bpm, 4), duration, pieces);
    }
    // Trozos editados en los que suena el tramo [from, to) del resultado sin recortes.
    std::vector<std::pair<double, double>> ranges(double from, double to) const;
};

// Aplica los recortes con fundidos cortos en los cortes. La misma lista vale para todos los stems.
// Los pulsos de cada recorte se leen en el mapa que habia al hacerlo.
pipo::AudioBuffer applyClips(const pipo::AudioBuffer& audio, const pipo::TimeGrid& grid, const std::vector<ClipOp>& ops);
inline pipo::AudioBuffer applyClips(const pipo::AudioBuffer& audio, double bpm, const std::vector<ClipOp>& ops) {
    return applyClips(audio, pipo::TimeGrid::constant(bpm, 4), ops);
}

// Copia el audio original alrededor de cada marcador fijo a su sitio en la rejilla: el ataque cae
// exactamente donde toca (el estirador solo lo garantiza a unos milisegundos).
void spliceAnchors(pipo::AudioBuffer& output, const pipo::AudioBuffer& source, const EditedBeats& beats,
                   const pipo::WarpPlan& plan);

juce::String editsToString(const BeatEdits& beats, const std::vector<ClipOp>& clips);
void editsFromXml(const juce::XmlElement& parent, BeatEdits& beats, std::vector<ClipOp>& clips);
void editsToXml(juce::XmlElement& parent, const BeatEdits& beats, const std::vector<ClipOp>& clips);

} // namespace pipoapp
