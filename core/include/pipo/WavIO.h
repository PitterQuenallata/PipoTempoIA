#pragma once
#include <filesystem>
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipo {

enum class WavFormat { Pcm24, Float32 };

AudioBuffer readWav(const std::filesystem::path& path);
// Devuelve el numero de muestras recortadas (solo posible en PCM24).
std::size_t writeWav(const std::filesystem::path& path, const AudioBuffer& audio, WavFormat format);

} // namespace pipo
