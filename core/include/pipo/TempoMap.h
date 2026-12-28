#pragma once
#include <utility>
#include <vector>
#include "pipo/BeatTracker.h"

namespace pipo {

// Correspondencia monotona tiempo de origen <-> numero de beat.
class TempoMap {
public:
    // tightness 0..1: 0 = muy suavizado, 1 = sigue cada beat detectado.
    static TempoMap fit(const std::vector<Beat>& beats, double tightness);
    // Tiempos ya conocidos de beats consecutivos (estrictamente crecientes, al menos 2).
    static TempoMap fromBeatTimes(std::vector<double> times);

    // El mismo mapa con una correccion local: (pulso, segundos que se suman), lineal a tramos y nula
    // fuera de sus extremos. Sin nudos es el mapa tal cual. Debe seguir siendo creciente.
    TempoMap bent(std::vector<std::pair<double, double>> knots) const;

    double timeAt(double beat) const;
    double beatAt(double time) const;
    const std::vector<double>& beatTimes() const { return bend_.empty() ? times_ : bentTimes_; }

private:
    double straightTimeAt(double beat) const;
    double offsetAt(double beat) const;
    std::vector<std::pair<double, double>> bend_;
    std::vector<double> bentTimes_;
    std::vector<double> times_;
    double headPeriod_ = 0, tailPeriod_ = 0; // para extrapolar
};

} // namespace pipo
