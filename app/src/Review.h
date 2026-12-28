// "Revisar": una sola lista, en palabras llanas, de lo que merece la pena mirar. Junta los tramos de otro
// tempo, los compases raros y las dudas del detector. No decide nada: solo describe y ofrece acciones.
#pragma once
#include <juce_core/juce_core.h>

#include <utility>
#include <vector>

#include "Controller.h"

namespace pipoapp {

enum class ReviewAct {
    none,
    listen,      // escuchar [from, to] (para las partes de un grupo)
    respect,     // tramo: conservar su tempo
    straighten,  // tramo: al tempo destino
    steps,       // tramo: un tempo por compas
    typeTempo,   // abre la casilla
    typeLimits,  // abre la casilla
    notASection, // quita el tramo
    bar,         // setBarAction(id, value)
    moveBar,     // abre la casilla
    dismiss,     // "Esta bien": from..to de cada una de `ranges`
    before, after, // escuchar el original o el resultado ahi
    tap,         // marcar el 1 a mano aqui
    undo,        // deshacer (un ajuste que ya no se puede aplicar)
};

struct ReviewAction {
    juce::String text, name;
    ReviewAct act = ReviewAct::none;
    double id = 0;
    int value = 0;
    std::vector<std::pair<double, double>> ranges; // segundos del original
};

struct ReviewItem {
    // Ordenados por importancia.
    enum class Kind { proposal, tempo, count, miscount, metre, change, weak };
    Kind kind = Kind::weak;
    juce::String key;        // estable: sirve para saber que fila se esta escuchando
    double from = 0, to = 0; // segundos del original
    juce::String title, detail;
    ReviewAction primary;
    std::vector<ReviewAction> more;
    // Pide una decision (cuenta en "lugares para decidir").
    bool pending() const { return kind == Kind::proposal || kind == Kind::count || kind == Kind::miscount; }
    // Lo bastante importante para abrir el panel solo.
    bool worthOpening() const { return pending() || kind == Kind::tempo; }
};

// Con `weak` salen tambien las propuestas de recortar o repetir sin pruebas claras (ajustes avanzados abiertos).
std::vector<ReviewItem> reviewItems(const Snapshot& snapshot, bool weak = false);
// "Listo: 135 BPM, 4/4. Hay 1 lugar para decidir."
juce::String reviewSummary(const Snapshot& snapshot, const std::vector<ReviewItem>& items);

// Lo que se escucha de un sitio: desde unos 2 compases antes hasta unos 2 despues (segundos del original).
std::pair<double, double> listenRange(const Snapshot& snapshot, double from, double to);

} // namespace pipoapp
