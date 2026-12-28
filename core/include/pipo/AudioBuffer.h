#pragma once
#include <cstddef>
#include <vector>

namespace pipo {

// Audio en float, un vector por canal (todos de la misma longitud).
struct AudioBuffer {
    double sampleRate = 0;
    std::vector<std::vector<float>> channels;

    AudioBuffer() = default;
    AudioBuffer(int numChannels, std::size_t frames, double rate)
        : sampleRate(rate), channels(static_cast<std::size_t>(numChannels), std::vector<float>(frames, 0.0f)) {}

    int numChannels() const { return static_cast<int>(channels.size()); }
    std::size_t frames() const { return channels.empty() ? 0 : channels.front().size(); }
    double duration() const { return sampleRate > 0 ? static_cast<double>(frames()) / sampleRate : 0.0; }

    std::vector<float> mono() const {
        std::vector<float> m(frames(), 0.0f);
        for (const auto& c : channels)
            for (std::size_t i = 0; i < m.size(); ++i) m[i] += c[i] / static_cast<float>(channels.size());
        return m;
    }
};

} // namespace pipo
