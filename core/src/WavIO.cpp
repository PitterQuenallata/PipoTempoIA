#include "pipo/PathText.h"
#include "pipo/WavIO.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

namespace pipo {

AudioBuffer readWav(const std::filesystem::path& path) {
    drwav wav;
#ifdef _WIN32
    const bool ok = drwav_init_file_w(&wav, path.c_str(), nullptr);
#else
    const bool ok = drwav_init_file(&wav, path.c_str(), nullptr);
#endif
    if (!ok) throw Error("No se puede abrir como WAV: " + pathText(path));
    struct Closer {
        drwav* w;
        ~Closer() { drwav_uninit(w); }
    } closer{&wav};

    if (wav.channels < 1 || wav.channels > 32) throw Error("Numero de canales no admitido");
    if (wav.totalPCMFrameCount > static_cast<drwav_uint64>(384000) * 3600) throw Error("Archivo demasiado largo");

    AudioBuffer out(wav.channels, static_cast<std::size_t>(wav.totalPCMFrameCount), wav.sampleRate);
    std::vector<float> chunk(4096 * wav.channels);
    std::size_t done = 0;
    while (done < out.frames()) {
        const auto want = std::min<std::size_t>(4096, out.frames() - done);
        const auto got = static_cast<std::size_t>(drwav_read_pcm_frames_f32(&wav, want, chunk.data()));
        if (got == 0) break;
        for (std::size_t i = 0; i < got; ++i)
            for (unsigned c = 0; c < wav.channels; ++c) out.channels[c][done + i] = chunk[i * wav.channels + c];
        done += got;
    }
    for (auto& c : out.channels) c.resize(done); // archivo truncado
    return out;
}

std::size_t writeWav(const std::filesystem::path& path, const AudioBuffer& audio, WavFormat format) {
    drwav_data_format fmt{};
    fmt.container = drwav_container_riff;
    fmt.format = format == WavFormat::Float32 ? DR_WAVE_FORMAT_IEEE_FLOAT : DR_WAVE_FORMAT_PCM;
    fmt.channels = static_cast<drwav_uint32>(audio.numChannels());
    fmt.sampleRate = static_cast<drwav_uint32>(std::llround(audio.sampleRate));
    fmt.bitsPerSample = format == WavFormat::Float32 ? 32 : 24;

    drwav wav;
#ifdef _WIN32
    const bool ok = drwav_init_file_write_w(&wav, path.c_str(), &fmt, nullptr);
#else
    const bool ok = drwav_init_file_write(&wav, path.c_str(), &fmt, nullptr);
#endif
    if (!ok) throw Error("No se puede escribir: " + pathText(path));

    const std::size_t channels = fmt.channels, bytes = fmt.bitsPerSample / 8;
    std::vector<std::uint8_t> raw(4096 * channels * bytes);
    std::vector<float> floats(4096 * channels);
    std::size_t clipped = 0;
    bool failed = false;
    for (std::size_t done = 0; done < audio.frames() && !failed;) {
        const auto n = std::min<std::size_t>(4096, audio.frames() - done);
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t c = 0; c < channels; ++c) {
                const float v = audio.channels[c][done + i];
                if (format == WavFormat::Float32) {
                    floats[i * channels + c] = v;
                } else {
                    const long long q = std::llround(static_cast<double>(v) * 8388608.0);
                    const long long s = std::clamp<long long>(q, -8388608, 8388607);
                    if (q != s && std::abs(v) > 1.0f) ++clipped;
                    std::uint8_t* p = raw.data() + (i * channels + c) * 3;
                    p[0] = static_cast<std::uint8_t>(s & 0xff);
                    p[1] = static_cast<std::uint8_t>((s >> 8) & 0xff);
                    p[2] = static_cast<std::uint8_t>((s >> 16) & 0xff);
                }
            }
        const void* data = format == WavFormat::Float32 ? static_cast<const void*>(floats.data()) : raw.data();
        failed = drwav_write_pcm_frames(&wav, n, data) != n;
        done += n;
    }
    drwav_uninit(&wav);
    if (failed) throw Error("Error al escribir: " + pathText(path));
    return clipped;
}

} // namespace pipo
