#include "PreviewPlayer.h"

#include <algorithm>
#include <cmath>

namespace pipoapp {

void PreviewPlayer::setData(std::shared_ptr<PreviewData> data) {
    {
        const juce::SpinLock::ScopedLockType lock(lock_);
        if (data) data->id = nextId_++;
        data_.swap(data);
    }
    // `data` es ahora el anterior: se libera aqui, fuera del cerrojo y lejos del hilo de audio.
}

void PreviewPlayer::seek(double sourceTime) {
    seekTarget_ = sourceTime;
    ++seekGeneration_;
}

double PreviewPlayer::position() const {
    return seekGeneration_ != seenSeek_ ? seekTarget_.load() : sourceTime_.load(); // puede ser < 0 (anacrusa del resultado)
}

namespace {
// Interpolacion cubica (Hermite); fuera del archivo, silencio.
float sampleAt(const std::vector<float>& x, double position) noexcept {
    const auto i = static_cast<std::int64_t>(std::floor(position));
    const auto n = static_cast<std::int64_t>(x.size());
    const auto at = [&](std::int64_t k) { return k >= 0 && k < n ? x[static_cast<std::size_t>(k)] : 0.0f; };
    const auto f = static_cast<float>(position - static_cast<double>(i));
    if (f == 0.0f) return at(i);
    const float a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
    return b + 0.5f * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
}
} // namespace

float clickSample(const Click& c, double dt) {
    const double frequency = c.level == 2 ? 2400.0 : c.level == 1 ? 2000.0 : c.level == 0 ? 1600.0 : 1100.0;
    const double level = c.level == 2 ? 0.5 : c.level == 1 ? 0.38 : c.level == 0 ? 0.28 : 0.12;
    return static_cast<float>(level * std::sin(juce::MathConstants<double>::twoPi * frequency * dt) * std::exp(-dt / 0.006));
}

void PreviewPlayer::process(juce::AudioBuffer<float>& buffer, double sampleRate) noexcept {
    if (!playing_ || sampleRate <= 0) return;
    const juce::SpinLock::ScopedTryLockType lock(lock_);
    if (!lock.isLocked()) { // se esta cambiando el audio: un bloque de silencio
        buffer.clear();
        return;
    }
    const PreviewData* d = data_.get();
    if (d == nullptr || d->source == nullptr) return;

    const bool result = useResult_ && d->result != nullptr && d->targetBpm > 0;
    const pipo::AudioBuffer& audio = result ? *d->result : *d->source;
    const std::uint32_t generation = seekGeneration_;
    const bool sought = generation != seenSeek_;
    if (sought || d->id != dataId_ || result != streamIsResult_) {
        const double from = sought ? seekTarget_.load() : sourceTime_.load();
        streamTime_ = juce::jlimit(0.0, audio.duration(), result ? d->toResult(from) : from);
        seenSeek_ = generation;
        dataId_ = d->id;
        streamIsResult_ = result;
    }
    if (streamTime_ >= audio.duration() && !sought) streamTime_ = 0; // volver a empezar tras el final

    const int frames = buffer.getNumSamples(), channels = buffer.getNumChannels();
    buffer.clear();
    const int in = audio.numChannels();
    const double rate = audio.sampleRate, step = 1.0 / sampleRate, duration = audio.duration();
    const float gain = volume_;
    const auto& clicks = result ? d->resultClicks : d->sourceClicks;
    const bool click = metronome_;
    constexpr double clickLength = 0.03;
    auto next = std::lower_bound(clicks.begin(), clicks.end(), streamTime_ - clickLength,
                                 [](const Click& c, double t) { return c.time < t; });
    double t = streamTime_;
    int i = 0;
    for (; i < frames && t < duration; ++i, t += step) {
        const double position = t * rate;
        float tick = 0;
        while (next != clicks.end() && next->time + clickLength <= t) ++next;
        if (next != clicks.end() && t >= next->time && (click || next->always))
            tick = clickSample(*next, t - next->time);
        for (int c = 0; c < channels; ++c) {
            float v = sampleAt(audio.channels[static_cast<std::size_t>(juce::jmin(c, in - 1))], position);
            if (channels == 1 && in > 1) v = 0.5f * (v + sampleAt(audio.channels[1], position));
            buffer.setSample(c, i, gain * juce::jlimit(-1.0f, 1.0f, (click ? 0.7f * v : v) + tick));
        }
    }
    streamTime_ = t;
    if (t >= duration) playing_ = false;
    sourceTime_ = result ? d->toSource(t) : t;
    ++blocks_;
}

} // namespace pipoapp
