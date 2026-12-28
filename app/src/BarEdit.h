// Correccion por compases: mover un "1", correr la cuenta, recontar un compas y marcar a mano.
// Solo trabaja con instantes e indices: no toca audio y no sabe nada de la interfaz.
#pragma once
#include <utility>
#include <vector>

namespace pipoapp {

// Cambio hecho por la persona. Los instantes son segundos del original. Se aplican en orden y cada uno
// se refiere a los compases que habia al hacerlo.
struct BarEdit {
    enum class Type { move, shift, count, passage };
    Type type = Type::move;
    double at = -1;            // instante del "1" al que se refiere (move: antes de moverlo)
    double to = -1;            // move: donde se puso
    int amount = 0;            // shift: +1 un tiempo despues, -1 antes; count: +1 falta un tiempo, -1 sobra
    bool onward = false;       // shift: de ese compas en adelante
    std::vector<double> lines; // passage: los "1" marcados a mano
    bool operator==(const BarEdit&) const = default;
};

// El mapa de pulsos y sus lineas de compas.
struct BarState {
    std::vector<double> times; // instante de cada pulso del mapa, creciente
    std::vector<int> lines;    // indice de pulso de cada linea de compas (puede salirse del mapa)
    std::vector<int> source;   // de que pulso anterior sale cada uno (-1: nuevo)
    std::vector<char> placed;  // colocado a mano: su ataque se copia en su sitio exacto
    double timeAt(int beat) const; // con extrapolacion fuera del mapa
    double period(int beat) const; // duracion local de un pulso
    int lineNear(double time) const;  // indice en `lines`, o -1 si ninguna esta a menos de un pulso
};

BarState makeBarState(std::vector<double> times, std::vector<int> lines);

// false: el cambio no se puede aplicar (no encaja) y el estado queda como estaba.
bool applyBarEdit(BarState& state, const BarEdit& edit, int beatsPerBar);

// Limites entre los que puede moverse el "1" de la linea `line` sin salirse de sus dos compases.
std::pair<double, double> moveLimits(const BarState& state, int line);

// Iman: el golpe fuerte cercano; si no hay ninguno, el ataque mas cercano; si tampoco, `time`.
double magnetTime(const std::vector<double>& onsets, const std::vector<float>& strength, double time, double window);
// Golpes fuertes de [from, to].
std::vector<double> strongHits(const std::vector<double>& onsets, const std::vector<float>& strength, double from, double to);

struct TapFit {
    std::vector<double> bars; // "1" propuestos (vacio: no hay bastantes marcas coherentes)
    int rejected = 0;         // marcas descartadas
    int filled = 0;           // compases puestos entre dos marcas separadas
    double offset = 0;        // retraso constante que se ha descontado, en segundos
};
inline constexpr int kMinTaps = 3;
// `barHint`: duracion aproximada de un compas (0: no se sabe).
TapFit fitTaps(std::vector<double> taps, const std::vector<double>& onsets, const std::vector<float>& strength, double barHint);

} // namespace pipoapp
