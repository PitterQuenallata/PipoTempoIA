// Mapa de tempo y compas de la SALIDA, constante a tramos. Es la unica funcion pulso <-> tiempo del
// audio procesado: la usan el estirado, la rejilla, los clics, los cortes y las exportaciones.
#pragma once
#include <vector>

namespace pipo {

struct GridSegment {
    double beats = 0;     // pulsos que dura (el ultimo sigue indefinidamente)
    double bpm = 0;       // pulsos por minuto
    int beatsPerBar = 4;
    bool operator==(const GridSegment&) const = default;
};

class TimeGrid {
public:
    TimeGrid() = default;
    static TimeGrid constant(double bpm, int beatsPerBar);

    bool empty() const { return parts_.empty(); }
    bool singleTempo() const;  // mismo tempo en todas partes (el compas puede cambiar)
    // Anade un tramo al final (se une con el anterior si no cambia nada).
    void append(GridSegment segment);

    // Desde el principio de la salida, en segundos. Siempre en absoluto: no acumula redondeos.
    double seconds(double beat) const;
    double beat(double seconds) const;
    // Segundos que duran `length` pulsos desde `from`.
    double span(double from, double length) const;
    double bpmAt(double beat) const;
    double bpm() const { return parts_.empty() ? 0 : parts_.front().segment.bpm; }

    struct Bar {
        long long number = 1; // 1 es el primer compas de la salida
        double start = 0;     // pulso en el que empieza
        int beats = 4;        // pulsos por compas
    };
    Bar barAt(double beat) const;
    double barStart(long long number) const;

    // Los tramos [from, from + length). Fuera de [0, ...) sigue el primero o el ultimo.
    std::vector<GridSegment> slice(double from, double length) const;
    void erase(double from, double to); // quita esos pulsos; lo que sigue se adelanta
    std::vector<GridSegment> segments() const;

    bool operator==(const TimeGrid& other) const { return segments() == other.segments(); }

private:
    struct Part {
        GridSegment segment;
        double start = 0, seconds = 0; // pulso y segundo en que empieza
        double barOrigin = 0;          // pulso desde el que se cuentan sus compases
        long long barNumber = 1;       // numero del compas que empieza en `barOrigin`
    };
    void rebuild(std::vector<GridSegment> segments);
    const Part& partAt(double beat) const;
    std::vector<Part> parts_;
};

} // namespace pipo
