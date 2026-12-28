#pragma once
#include <vector>
#include "pipo/Common.h"

namespace pipo {

// Flujo espectral log-mel. El frame i esta centrado en el instante i * hopSeconds.
struct OnsetEnvelope {
    double hopSeconds = 0;
    std::vector<float> values; // normalizada: desviacion tipica 1, media local restada, >= 0
};

OnsetEnvelope computeOnsetEnvelope(const std::vector<float>& mono, double sampleRate, const Job& job = {});

} // namespace pipo
