#pragma once
#include "pipo/Stretcher.h"

namespace pipo {

class SignalsmithStretcher : public Stretcher {
public:
    AudioBuffer warp(const AudioBuffer& input, std::size_t outputFrames,
                     const PositionFn& sourcePosition, const Job& job) override;
};

} // namespace pipo
