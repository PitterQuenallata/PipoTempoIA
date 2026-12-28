// Inferencia de Beat This! (CPJKU, MIT) con ONNX Runtime.
// El preprocesado, el troceado y los nombres de los tensores siguen a beat_this (inference.py,
// preprocessing.py) y a mosynthkey/beat_this_cpp (MIT, (c) 2025 Masaki Ono / Melissa Audio),
// commit 07ab790. Codigo reescrito para pipoTempoIA.
#include "pipo/NeuralTracker.h"

#ifndef PIPO_WITH_ONNX

namespace pipo {
bool builtWithOnnx() { return false; }
std::unique_ptr<ActivationModel> makeBeatThisModel(const std::filesystem::path&) {
    throw Error("Esta version se compilo sin el motor de IA (PIPO_WITH_ONNX=OFF)");
}
} // namespace pipo

#else

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Sin inicializacion estatica: cargaria onnxruntime.dll dentro de DllMain al abrir el plugin.
#define ORT_API_MANUAL_INIT
#endif
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

#include "Dsp.h"
#include "pipo/PathText.h"

namespace pipo {
namespace {

constexpr int kRate = 22050, kFft = 1024, kHop = 441, kMels = 128;
constexpr std::ptrdiff_t kChunk = 1500, kBorder = 6;

// Remuestreo sinc con ventana de Kaiser (polifasico).
std::vector<float> resample(const std::vector<float>& in, int from) {
    if (from == kRate) return in;
    const int g = std::gcd(from, kRate);
    const std::int64_t up = kRate / g, down = from / g; // salida n <-> entrada n * down / up
    const double cutoff = 0.48 * std::min(1.0, static_cast<double>(kRate) / from); // ciclos/muestra de entrada
    const int half = static_cast<int>(std::ceil(24.0 / cutoff));
    const auto bessel = [](double x) {
        double sum = 1, term = 1;
        for (int k = 1; k < 40; ++k) {
            term *= (x / (2 * k)) * (x / (2 * k));
            sum += term;
        }
        return sum;
    };
    constexpr double beta = 9.0;
    const auto kernel = [&](double x) {
        const double r = x / half;
        if (std::abs(r) >= 1) return 0.0;
        const double s = x == 0 ? 2 * cutoff : std::sin(2 * dsp::kPi * cutoff * x) / (dsp::kPi * x);
        return s * bessel(beta * std::sqrt(1 - r * r)) / bessel(beta);
    };
    // Tablas por fase (si hubiera demasiadas, se calculan al vuelo).
    const bool table = up <= 1024;
    std::vector<std::vector<float>> phases(table ? static_cast<std::size_t>(up) : 0);
    for (std::size_t p = 0; p < phases.size(); ++p)
        for (int k = -half + 1; k <= half; ++k)
            phases[p].push_back(static_cast<float>(kernel(k - static_cast<double>(p) / static_cast<double>(up))));

    const auto n = static_cast<std::int64_t>(in.size());
    std::vector<float> out(static_cast<std::size_t>((n * up + down - 1) / down));
    for (std::size_t m = 0; m < out.size(); ++m) {
        const std::int64_t pos = static_cast<std::int64_t>(m) * down;
        const std::int64_t base = pos / up, phase = pos % up;
        double sum = 0;
        for (int k = -half + 1; k <= half; ++k) {
            const std::int64_t i = base + k;
            if (i < 0 || i >= n) continue;
            const double h = table ? phases[static_cast<std::size_t>(phase)][static_cast<std::size_t>(k + half - 1)]
                                   : kernel(k - static_cast<double>(phase) / static_cast<double>(up));
            sum += h * in[static_cast<std::size_t>(i)];
        }
        out[m] = static_cast<float>(sum);
    }
    return out;
}

// Escala mel de Slaney.
double hzToMel(double f) { return f < 1000 ? f * 3 / 200 : 15 + std::log(f / 1000) * 27 / std::log(6.4); }
double melToHz(double m) { return m < 15 ? m * 200 / 3 : 1000 * std::exp((m - 15) * std::log(6.4) / 27); }

// Igual que LogMelSpect de beat_this (torchaudio: center, reflect, Hann, normalized="frame_length",
// power=1, sin normalizar el area de los filtros), seguido de log1p(1000 x).
std::vector<float> logMel(const std::vector<float>& x, const Job& job) {
    const auto n = static_cast<std::ptrdiff_t>(x.size());
    if (n <= kFft) throw Error("Audio demasiado corto");
    const std::ptrdiff_t frames = 1 + n / kHop;

    std::vector<double> points(kMels + 2);
    const double lo = hzToMel(30), hi = hzToMel(11000);
    for (int i = 0; i < kMels + 2; ++i) points[static_cast<std::size_t>(i)] = melToHz(lo + (hi - lo) * i / (kMels + 1));
    struct Filter {
        int first = 0;
        std::vector<float> w;
    };
    std::vector<Filter> filters(kMels);
    for (std::size_t m = 0; m < kMels; ++m)
        for (int k = 0; k <= kFft / 2; ++k) {
            const double f = static_cast<double>(k) * (kRate / 2) / (kFft / 2);
            const double w = std::min((f - points[m]) / (points[m + 1] - points[m]),
                                      (points[m + 2] - f) / (points[m + 2] - points[m + 1]));
            if (w <= 0) continue;
            if (filters[m].w.empty()) filters[m].first = k;
            filters[m].w.push_back(static_cast<float>(w));
        }

    std::vector<float> window(kFft);
    for (int i = 0; i < kFft; ++i)
        window[static_cast<std::size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2 * dsp::kPi * i / kFft));
    const dsp::Fft fft(kFft);
    std::vector<std::complex<float>> buffer(kFft);
    std::vector<float> magnitude(kFft / 2 + 1), out(static_cast<std::size_t>(frames) * kMels);
    const float scale = 1.0f / std::sqrt(static_cast<float>(kFft));
    for (std::ptrdiff_t t = 0; t < frames; ++t) {
        if (t % 1024 == 0) job.check();
        for (std::ptrdiff_t i = 0; i < kFft; ++i) {
            std::ptrdiff_t p = t * kHop - kFft / 2 + i;
            if (p < 0) p = -p;
            if (p >= n) p = 2 * (n - 1) - p;
            buffer[static_cast<std::size_t>(i)] = x[static_cast<std::size_t>(p)] * window[static_cast<std::size_t>(i)];
        }
        fft.run(buffer);
        for (std::size_t k = 0; k < magnitude.size(); ++k) magnitude[k] = std::abs(buffer[k]) * scale;
        for (std::size_t m = 0; m < kMels; ++m) {
            double e = 0;
            for (std::size_t k = 0; k < filters[m].w.size(); ++k)
                e += filters[m].w[k] * magnitude[static_cast<std::size_t>(filters[m].first) + k];
            out[static_cast<std::size_t>(t) * kMels + m] = static_cast<float>(std::log1p(1000.0 * e));
        }
    }
    return out;
}

#ifdef _WIN32
// Carga onnxruntime.dll de la carpeta de este binario (exe o plugin) antes de usar la API:
// asi un fallo es un error normal y no una excepcion de la carga diferida.
void loadRuntime() {
    static const bool loaded = [] {
        HMODULE self = nullptr;
        std::wstring file(32768, L'\0');
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&loadRuntime), &self))
            return false;
        file.resize(GetModuleFileNameW(self, file.data(), static_cast<DWORD>(file.size())));
        file = file.substr(0, file.find_last_of(L"\\/") + 1) + L"onnxruntime.dll";
        if (!LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) return false;
        Ort::InitApi();
        return Ort::Global<void>::api_ != nullptr;
    }();
    if (!loaded)
        throw Error("No se puede cargar onnxruntime.dll. Instala Microsoft Visual C++ Redistributable (x64) "
                    "o vuelve a instalar pipoTempoIA");
}
#endif

class OnnxBeatModel : public ActivationModel {
public:
    explicit OnnxBeatModel(const std::filesystem::path& path) : env_(ORT_LOGGING_LEVEL_ERROR, "pipo") {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
            throw Error("No se encuentra el modelo de IA: " + pathText(path) + " (usa --model)");
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(4);
        options.DisableCpuMemArena(); // menos memoria residente; apenas cambia el tiempo
        options.DisableMemPattern();  // pico de ~1.5 a ~0.9 GB en la red, con salida identica
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        try {
            session_ = std::make_unique<Ort::Session>(env_, path.c_str(), options);
        } catch (const Ort::Exception& e) {
            throw Error("No se puede cargar el modelo de IA " + pathText(path) + ": " + e.what());
        }
    }

    Activations run(const AudioBuffer& audio, const Job& job) override {
        const auto mel = logMel(resample(audio.mono(), static_cast<int>(std::llround(audio.sampleRate))), job);
        const auto frames = static_cast<std::ptrdiff_t>(mel.size() / kMels);

        // Trozos de 1500 cuadros solapados; de cada uno se descartan 6 por borde
        // (split_piece / aggregate_prediction con overlap_mode="keep_first").
        std::vector<std::ptrdiff_t> starts;
        for (std::ptrdiff_t s = -kBorder; s < frames - kBorder; s += kChunk - 2 * kBorder) starts.push_back(s);
        if (frames > kChunk - 2 * kBorder) starts.back() = frames - (kChunk - kBorder);

        Activations result;
        result.beat.assign(static_cast<std::size_t>(frames), -1000.0f);
        result.downbeat = result.beat;
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        for (std::size_t c = starts.size(); c-- > 0;) { // al reves: gana el trozo anterior
            job.report(static_cast<double>(starts.size() - 1 - c) / static_cast<double>(starts.size()));
            const std::ptrdiff_t start = starts[c];
            const std::ptrdiff_t first = std::max<std::ptrdiff_t>(start, 0), last = std::min(start + kChunk, frames);
            const std::ptrdiff_t left = std::max<std::ptrdiff_t>(0, -start);
            const std::ptrdiff_t right = std::max<std::ptrdiff_t>(0, std::min(kBorder, start + kChunk - frames));
            const std::ptrdiff_t length = left + (last - first) + right;
            std::vector<float> input(static_cast<std::size_t>(length) * kMels, 0.0f);
            std::copy(mel.begin() + first * kMels, mel.begin() + last * kMels, input.begin() + left * kMels);

            const std::int64_t shape[3] = {1, length, kMels};
            auto tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape, 3);
            const char* inputs[] = {"input_spectrogram"};
            const char* outputs[] = {"beat", "downbeat"};
            try {
                auto values = session_->Run(Ort::RunOptions{nullptr}, inputs, &tensor, 1, outputs, 2);
                for (int o = 0; o < 2; ++o) {
                    const auto& value = values[static_cast<std::size_t>(o)];
                    if (value.GetTensorTypeAndShapeInfo().GetElementCount() != static_cast<std::size_t>(length))
                        throw Error("El modelo de IA devuelve un tamano inesperado");
                    const float* data = value.GetTensorData<float>();
                    auto& target = o == 0 ? result.beat : result.downbeat;
                    for (std::ptrdiff_t i = kBorder; i < length - kBorder; ++i)
                        if (start + i >= 0 && start + i < frames) target[static_cast<std::size_t>(start + i)] = data[i];
                }
            } catch (const Ort::Exception& e) {
                throw Error(std::string("Error al ejecutar el modelo de IA: ") + e.what());
            }
        }
        job.report(1.0);
        return result;
    }

private:
    Ort::Env env_;
    std::unique_ptr<Ort::Session> session_;
};

} // namespace

bool builtWithOnnx() { return true; }
std::unique_ptr<ActivationModel> makeBeatThisModel(const std::filesystem::path& path) {
#ifdef _WIN32
    loadRuntime();
#endif
    return std::make_unique<OnnxBeatModel>(path);
}

} // namespace pipo

#endif
