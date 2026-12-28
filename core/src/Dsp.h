#pragma once
// Utilidades internas de core (no forman parte de la interfaz publica).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

namespace pipo::dsp {

inline constexpr double kPi = std::numbers::pi;

inline double median(std::vector<double> v) {
    if (v.empty()) return 0;
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

// FFT radix-2 en sitio (tamano potencia de dos).
class Fft {
public:
    explicit Fft(std::size_t n) : n_(n), twiddles_(n / 2) {
        for (std::size_t i = 0; i < n / 2; ++i)
            twiddles_[i] = std::polar(1.0f, static_cast<float>(-2.0 * kPi * static_cast<double>(i) / static_cast<double>(n)));
    }
    void run(std::vector<std::complex<float>>& x) const {
        for (std::size_t i = 1, j = 0; i < n_; ++i) {
            std::size_t bit = n_ >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(x[i], x[j]);
        }
        for (std::size_t len = 2; len <= n_; len <<= 1) {
            const std::size_t step = n_ / len;
            for (std::size_t i = 0; i < n_; i += len)
                for (std::size_t k = 0; k < len / 2; ++k) {
                    const auto u = x[i + k];
                    const auto v = x[i + k + len / 2] * twiddles_[k * step];
                    x[i + k] = u + v;
                    x[i + k + len / 2] = u - v;
                }
        }
    }

private:
    std::size_t n_;
    std::vector<std::complex<float>> twiddles_;
};

// Energia de la primera diferencia en ventana centrada de 2 ms: un ataque en T
// cruza la mitad de su subida en T, sin latencia sistematica.
class AttackFinder {
public:
    AttackFinder(const std::vector<float>& mono, double sampleRate) : sr_(sampleRate), sum_(mono.size() + 1, 0.0) {
        float prev = 0;
        for (std::size_t i = 0; i < mono.size(); ++i) {
            const double d = static_cast<double>(mono[i]) - prev;
            prev = mono[i];
            sum_[i + 1] = sum_[i] + d * d;
        }
        half_ = static_cast<std::ptrdiff_t>(sampleRate * 0.001);
    }

    // Instante del ataque mas fuerte a +-`radius` s de `t`; false si no hay ataque nitido.
    bool find(double t, double radius, double& out) const {
        const auto n = static_cast<std::ptrdiff_t>(sum_.size() - 1);
        const auto c = static_cast<std::ptrdiff_t>(std::llround(t * sr_));
        const auto r = static_cast<std::ptrdiff_t>(radius * sr_);
        const auto a = std::max<std::ptrdiff_t>(0, c - r), b = std::min(n - 1, c + r);
        if (b <= a) return false;

        // Mayor subida de energia en ~3 ms.
        const auto step = static_cast<std::ptrdiff_t>(sr_ * 0.003);
        double bestRise = 0;
        std::ptrdiff_t at = -1;
        for (std::ptrdiff_t i = a; i <= b; ++i) {
            const double rise = energy(i + step / 2) - energy(i - step / 2);
            if (rise > bestRise) {
                bestRise = rise;
                at = i;
            }
        }
        if (at < 0) return false;

        const auto ms = [&](double v) { return static_cast<std::ptrdiff_t>(sr_ * v * 0.001); };
        double peak = 0;
        for (std::ptrdiff_t i = at; i <= at + ms(8); ++i) peak = std::max(peak, energy(i));
        double floor = 0;
        int count = 0;
        for (std::ptrdiff_t i = at - ms(25); i < at - ms(5); i += ms(1), ++count) floor += energy(i);
        floor /= std::max(count, 1);
        if (peak <= 0 || peak < 2.5 * floor) return false; // ataque blando o enmascarado

        // Primer instante que alcanza el 40 % de la subida.
        const double threshold = floor + 0.4 * (peak - floor);
        std::ptrdiff_t i = at - ms(10);
        while (i < at + ms(8) && energy(i) < threshold) ++i;
        // La ventana adelanta los ataques impulsivos: primera muestra de la ventana que
        // alcanza por si sola una fraccion apreciable del nivel del ataque.
        const auto last = std::min(n - 1, i + half_);
        std::ptrdiff_t j = std::max<std::ptrdiff_t>(0, i - half_);
        while (j < last && sum_[static_cast<std::size_t>(j + 1)] - sum_[static_cast<std::size_t>(j)] < threshold) ++j;
        out = static_cast<double>(j < last ? j : i) / sr_;
        return true;
    }

private:
    double energy(std::ptrdiff_t i) const {
        const auto n = static_cast<std::ptrdiff_t>(sum_.size() - 1);
        const auto a = std::clamp<std::ptrdiff_t>(i - half_, 0, n), b = std::clamp<std::ptrdiff_t>(i + half_, 0, n);
        return (sum_[static_cast<std::size_t>(b)] - sum_[static_cast<std::size_t>(a)]) / static_cast<double>(2 * half_);
    }
    double sr_;
    std::vector<double> sum_;
    std::ptrdiff_t half_ = 1;
};

} // namespace pipo::dsp
