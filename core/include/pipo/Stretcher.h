#pragma once
#include <cstddef>
#include <functional>
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipo {

class Stretcher {
public:
    // Posicion (en muestras de entrada) que debe sonar en la muestra de salida dada.
    // Debe ser no decreciente y aceptar posiciones negativas (preroll).
    using PositionFn = std::function<double(double)>;

    virtual ~Stretcher() = default;
    // Cambia la duracion sin cambiar el tono. Fuera del archivo la entrada es silencio.
    virtual AudioBuffer warp(const AudioBuffer& input, std::size_t outputFrames,
                             const PositionFn& sourcePosition, const Job& job) = 0;
};

} // namespace pipo
