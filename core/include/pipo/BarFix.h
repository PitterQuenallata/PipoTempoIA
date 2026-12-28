// "Completar compases": encuentra compases con pulsos de mas o de menos y los completa cortando o
// repitiendo audio sobre la rejilla ya conformada (sin estirar nada).
#pragma once
#include <vector>
#include "pipo/AudioBuffer.h"
#include "pipo/Conformer.h"

namespace pipo {

struct BarIssue {
    enum class Kind { slip, shortBar, longBar, unclear };
    Kind kind = Kind::unclear;
    int start = 0;       // primer pulso del compas (indice en el mapa)
    int counted = 0;     // pulsos que marco el detector
    int beats = 0;       // pulsos que dura de verdad segun el tempo local
    double time = 0;     // segundos en el original
    double confidence = 0;
};
inline constexpr double kAutoBarConfidence = 0.6; // a partir de aqui se aplica solo

struct BarReport {
    std::vector<int> starts;       // primer pulso de cada compas
    std::vector<BarIssue> issues;
};
BarReport findBarIssues(const Analysis& analysis, int beatsPerBar);

// Renumera los pulsos de los compases `slips` (error del detector, no del audio). `source[i]` dice de
// que pulso anterior sale cada pulso nuevo (-1: interpolado).
Analysis renumberBars(const Analysis& analysis, const std::vector<BarIssue>& slips, std::vector<int>& source);

// Tramo de la salida, en pulsos de la rejilla sin editar. Puede salirse del audio (silencio).
struct Piece {
    double from = 0, length = 0;
    bool operator==(const Piece&) const = default;
};
struct Splice {
    double at = 0, remove = 0; // se quitan `remove` pulsos desde `at`
    double from = 0, insert = 0; // y ahi se ponen `insert` pulsos copiados de `from`
};

// Si conviene mas quitar (true) o anadir pulsos a un compas de `beats` cuando deben ser `size`.
bool preferCut(int beats, int size);
// Corte o repeticion para un compas que empieza en el pulso `bar` de `audio` (ya en rejilla).
Splice planSplice(const AudioBuffer& audio, double framesPerBeat, double bar, int beats, int size, bool cut);
// Con mapa de tempo por tramos (solo se copia audio que vaya al mismo tempo).
Splice planSplice(const AudioBuffer& audio, const TimeGrid& grid, double bar, int beats, int size, bool cut);
// Lista de tramos tras aplicar los empalmes (ordenados por `at`, sin solaparse) a `total` pulsos.
std::vector<Piece> assemblePieces(double total, std::vector<Splice> splices);
// Junta los tramos con fundidos cortos que acaban justo en la union. Vale igual para cada stem.
AudioBuffer renderPieces(const AudioBuffer& audio, double framesPerBeat, const std::vector<Piece>& pieces);
AudioBuffer renderPieces(const AudioBuffer& audio, const TimeGrid& grid, const std::vector<Piece>& pieces);
// El mapa que queda tras juntar esos tramos.
TimeGrid piecesGrid(const TimeGrid& grid, const std::vector<Piece>& pieces);

} // namespace pipo
