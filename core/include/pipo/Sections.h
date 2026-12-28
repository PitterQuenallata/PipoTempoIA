// Anclaje de compases (los primeros tiempos fiables mandan sobre el conteo de pulsos) y deteccion de
// tramos con otro tempo.
#pragma once
#include <utility>
#include <vector>

#include "pipo/Conformer.h"

namespace pipo {

// Tramo del original cuyos pulsos se han vuelto a contar entre primeros tiempos fiables.
struct Recount {
    enum class Kind { tempo, slip, unclear };
    Kind kind = Kind::slip;
    double from = 0, to = 0;  // segundos
    int counted = 0, beats = 0; // pulsos antes y despues
};

struct Anchoring {
    std::vector<Recount> recounts;
    std::vector<std::pair<double, double>> doubts; // tramos sin pruebas suficientes (no se tocan)
    std::vector<int> source; // de que pulso anterior sale cada pulso (-1: nuevo); vacio: sin cambios
};

// Donde el conteo entre primeros tiempos fiables no cuadra con compases de `beatsPerBar` pulsos,
// reparte los pulsos que tocan en cada compas (sin cortar audio). Los compases realmente cortos o
// largos se dejan como estan. No toca los pulsos marcados en `locked` (puestos por la persona).
Anchoring anchorBars(Analysis& analysis, int beatsPerBar, const std::vector<bool>& locked = {});

// El mapa sigue exactamente los pulsos en los tramos dados (indices, ambos incluidos) y vuelve al
// suavizado en unos pulsos.
void followBeats(Analysis& analysis, const std::vector<std::pair<int, int>>& ranges);

struct BarTempo {
    double bpm = 0;      // pulsos por minuto del compas
    int beats = 4;
    bool reliable = true; // false: sin pulso claro, no cuenta como prueba
};

struct TempoRun {
    int first = 0, last = 0;  // compases [first, last)
    double natural = 0, base = 0; // tempo del tramo y el de los compases que lo rodean
    bool toEnd = false;
};

// Tramos que se apartan de forma sostenida del tempo de la cancion. La deriva lenta no es un tramo.
std::vector<TempoRun> findTempoRuns(const std::vector<BarTempo>& bars);
// Tempo "natural" y de referencia de un tramo elegido a mano.
TempoRun measureRun(const std::vector<BarTempo>& bars, int first, int last);

} // namespace pipo
