// Cromagrama con correccion de afinacion, separacion de armonicos por minimos cuadrados no
// negativos, croma del bajo y Viterbi para que los acordes no parpadeen.
// Portado de PipoEdit (core/src/harmony.cpp, (c) Pitter Quenallata) a peticion de su autor.
#include "pipo/Harmony.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>

#include "Dsp.h"

namespace pipo {
namespace {

constexpr double kPi = dsp::kPi, kRate = 11025;
constexpr int kLow = Harmony::kLowNote, kNotes = Harmony::kNoteCount, kHop = 1024; // Mi1..Si6, 93 ms
constexpr int kBins = kNotes + 32; // semitonos observados, con sitio para armonicos
constexpr int kStates = Harmony::kStates; // 12 raices x 8 calidades + sin acorde
constexpr float kChange = 0.55f; // coste de cambiar de acorde
using Vec = std::array<float, kNotes>;
using Chroma = std::array<double, 12>;

class FFT {
public:
    explicit FFT(int n) : n_(n), tw_((std::size_t)n / 2), win_((std::size_t)n), x_((std::size_t)n) {
        for (int i = 0; i < n / 2; ++i) tw_[(std::size_t)i] = std::polar(1.f, float(-2 * kPi * i / n));
        for (int i = 0; i < n; ++i) win_[(std::size_t)i] = float((0.5 - 0.5 * std::cos(2 * kPi * i / n)) * 4 / n);
    }
    int size() const { return n_; }
    // Magnitudes de la ventana centrada en `center`.
    void run(const std::vector<float> &s, std::int64_t center, std::vector<float> &mag) {
        for (int i = 0; i < n_; ++i) {
            const std::int64_t k = center - n_ / 2 + i;
            x_[(std::size_t)i] = k >= 0 && k < (std::int64_t)s.size() ? s[(std::size_t)k] * win_[(std::size_t)i] : 0.f;
        }
        for (int i = 1, j = 0; i < n_; ++i) {
            int bit = n_ >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(x_[(std::size_t)i], x_[(std::size_t)j]);
        }
        for (int len = 2; len <= n_; len <<= 1)
            for (int i = 0; i < n_; i += len)
                for (int k = 0; k < len / 2; ++k) {
                    auto &a = x_[(std::size_t)(i + k)], &b = x_[(std::size_t)(i + k + len / 2)];
                    const auto w = tw_[(std::size_t)(k * (n_ / len))];
                    const std::complex<float> v(b.real() * w.real() - b.imag() * w.imag(), b.real() * w.imag() + b.imag() * w.real());
                    b = a - v;
                    a += v;
                }
        mag.resize((std::size_t)n_ / 2);
        for (int i = 0; i < n_ / 2; ++i) mag[(std::size_t)i] = std::abs(x_[(std::size_t)i]);
    }
private:
    int n_;
    std::vector<std::complex<float>> tw_;
    std::vector<float> win_;
    std::vector<std::complex<float>> x_;
};

struct Peak { float midi, mag; };

void peaks(const std::vector<float> &m, int n, double lo, double hi, std::vector<Peak> &out) {
    const double hz = kRate / n;
    const int a = std::max(2, int(lo / hz)), b = std::min(n / 2 - 2, int(hi / hz));
    for (int i = a; i <= b; ++i) {
        const float c = m[(std::size_t)i], l = m[(std::size_t)i - 1], r = m[(std::size_t)i + 1];
        if (c <= l || c < r || c < 1e-5f) continue;
        const double la = std::log(l + 1e-9), lc = std::log(c + 1e-9), lr = std::log(r + 1e-9);
        const double d = 0.5 * (la - lr) / (la - 2 * lc + lr);
        const double f = (i + d) * hz;
        if (f < lo || f >= hi) continue;
        out.push_back({float(69 + 12 * std::log2(f / 440)), c});
    }
}

struct Quality { std::vector<int> notes; double prior; };
const std::array<Quality, 8> kQualities{{{{0, 4, 7}, 0}, {{0, 3, 7}, 0}, {{0, 4, 7, 10}, -.035}, {{0, 4, 7, 11}, -.035},
                                        {{0, 3, 7, 10}, -.035}, {{0, 3, 6}, -.05}, {{0, 5, 7}, -.05}, {{0, 2, 7}, -.06}}};

// Camino de Viterbi: quedarse es gratis, cambiar cuesta kChange.
std::vector<int> viterbi(const std::vector<std::array<float, kStates>>& score,
                         const std::array<float, kStates>& bias, const std::vector<float>& weight) {
    const auto T = score.size();
    std::vector<std::array<std::uint8_t, kStates>> from(T);
    std::array<float, kStates> v{};
    for (std::size_t t = 0; t < T; ++t) {
        const auto top = std::max_element(v.begin(), v.end());
        const float jump = *top - kChange;
        const auto prev = static_cast<std::uint8_t>(top - v.begin());
        for (int s = 0; s < kStates; ++s) {
            const auto i = static_cast<std::size_t>(s);
            const bool stay = v[i] >= jump;
            from[t][i] = stay ? static_cast<std::uint8_t>(s) : prev;
            v[i] = (stay ? v[i] : jump) + score[t][i] + bias[i] * weight[t];
        }
    }
    std::vector<int> path(T);
    int s = static_cast<int>(std::max_element(v.begin(), v.end()) - v.begin());
    for (std::size_t t = T; t-- > 0;) {
        path[t] = s;
        s = from[t][static_cast<std::size_t>(s)];
    }
    return path;
}

// Acordes a partir de unidades (cuadros o pulsos) con sus limites en segundos.
std::vector<Chord> decode(const std::vector<std::array<float, kStates>>& score,
                          const std::array<float, kStates>& bias, const std::vector<float>& frames,
                          const std::vector<double>& edges) {
    std::vector<Chord> out;
    if (score.empty()) return out;
    const auto path = viterbi(score, bias, frames);
    for (std::size_t t = 0; t < score.size();) {
        std::size_t u = t;
        double sum = 0, count = 0;
        while (u < score.size() && path[u] == path[t]) {
            sum += score[u][static_cast<std::size_t>(path[u])];
            count += frames[u];
            ++u;
        }
        const int st = path[t];
        const bool none = st == kStates - 1;
        out.push_back({edges[t], edges[u], none ? -1 : st / 8, none ? 0 : st % 8,
                       none ? 0.f : static_cast<float>(std::clamp((sum / count - 0.72) / 0.35, 0.0, 1.0))});
        t = u;
    }
    return out;
}

} // namespace

int relativeKey(int key, bool minor) { return (key + (minor ? 3 : 9)) % 12; }

std::vector<float> resample(const std::vector<float>& input, double fromRate, double toRate, const Job& job) {
    if (input.empty() || fromRate <= 0 || toRate <= 0) return {};
    if (fromRate == toRate) return input;
    const double ratio = fromRate / toRate, cutoff = 0.92 * std::min(1.0, toRate / fromRate);
    const double half = 16.0 / cutoff; // 16 cruces por cero a cada lado
    std::vector<float> out(static_cast<std::size_t>(static_cast<double>(input.size()) / ratio));
    // Tabla del nucleo sinc con ventana de Blackman.
    constexpr int kSteps = 512;
    std::vector<float> table(static_cast<std::size_t>(16 * kSteps + 2), 0.f);
    for (int i = 0; i <= 16 * kSteps; ++i) {
        const double z = static_cast<double>(i) / kSteps, w = 0.42 + 0.5 * std::cos(kPi * z / 16) + 0.08 * std::cos(2 * kPi * z / 16);
        table[static_cast<std::size_t>(i)] = static_cast<float>(cutoff * (i ? std::sin(kPi * z) / (kPi * z) : 1.0) * w);
    }
    const auto n = static_cast<std::ptrdiff_t>(input.size());
    for (std::size_t o = 0; o < out.size(); ++o) {
        if (o % 65536 == 0) job.check();
        const double at = static_cast<double>(o) * ratio;
        const auto a = std::max<std::ptrdiff_t>(0, static_cast<std::ptrdiff_t>(std::ceil(at - half)));
        const auto b = std::min<std::ptrdiff_t>(n - 1, static_cast<std::ptrdiff_t>(std::floor(at + half)));
        double sum = 0;
        for (auto i = a; i <= b; ++i) {
            const double z = std::min(16.0, std::abs(static_cast<double>(i) - at) * cutoff) * kSteps;
            const auto k = static_cast<std::size_t>(z);
            const float f = static_cast<float>(z - static_cast<double>(k));
            sum += input[static_cast<std::size_t>(i)] * (table[k] + f * (table[k + 1] - table[k]));
        }
        out[o] = static_cast<float>(sum);
    }
    return out;
}

Harmony analyzeHarmony(const AudioBuffer& audio, const Job& job) {
    Harmony h;
    h.duration = audio.duration();
    h.hop = kHop / kRate;
    const auto x = resample(audio.mono(), audio.sampleRate, kRate, job.slice(0.0, 0.2));
    const int T = static_cast<int>(x.size() / kHop) + (x.empty() ? 0 : 1);
    if (T < 4) return h;
    FFT big(8192), small(4096);
    std::vector<float> mb, ms;
    std::vector<std::vector<Peak>> pk((std::size_t)T);
    double cs = 0, sn = 0;
    for (int t = 0; t < T; ++t) {
        job.report(0.2 + 0.4 * t / T);
        big.run(x, std::int64_t(t) * kHop, mb);
        small.run(x, std::int64_t(t) * kHop, ms);
        auto &p = pk[(std::size_t)t];
        peaks(mb, big.size(), 39, 175, p);
        peaks(ms, small.size(), 175, 4200, p);
        for (const auto &q : p)
            if (q.midi > 45 && q.midi < 90) { const double a = 2 * kPi * q.midi; cs += q.mag * std::cos(a); sn += q.mag * std::sin(a); }
    }
    const double tune = std::atan2(sn, cs) / (2 * kPi);
    h.tuning = tune * 100;

    // Notas: P ≈ D·a con a ≥ 0, donde D es la serie armónica de cada nota.
    constexpr int H = 8;
    int at[H];
    float amp[H];
    for (int k = 0; k < H; ++k) { at[k] = int(std::lround(12 * std::log2(k + 1.0))); amp[k] = float(std::pow(0.7, k)); }
    h.notes.assign((std::size_t)T, Vec{});
    std::vector<float> energy((std::size_t)T);
    for (int t = 0; t < T; ++t) {
        std::array<float, kBins> P{}, R{};
        for (const auto &q : pk[(std::size_t)t]) {
            const double m = q.midi - tune;
            const int n = int(std::lround(m)) - kLow;
            const double off = m - std::lround(m);
            if (n >= 0 && n < kBins) P[(std::size_t)n] += q.mag * q.mag * float(std::exp(-8 * off * off));
        }
        float e = 0;
        for (float &v : P) { e += v; v = std::pow(v, 0.25f); } // comprime: que un golpe fuerte no tape al resto
        energy[(std::size_t)t] = e;
        job.report(0.6 + 0.35 * t / T);
        Vec &a = h.notes[(std::size_t)t];
        for (int n = 0; n < kNotes; ++n) a[(std::size_t)n] = P[(std::size_t)n] + 1e-6f;
        for (int it = 0; it < 40; ++it) {
            R.fill(1e-6f);
            for (int n = 0; n < kNotes; ++n)
                for (int k = 0; k < H && n + at[k] < kBins; ++k) R[(std::size_t)(n + at[k])] += amp[k] * a[(std::size_t)n];
            for (int n = 0; n < kNotes; ++n) {
                float up = 0, dn = 1e-3f;
                for (int k = 0; k < H && n + at[k] < kBins; ++k) { up += amp[k] * P[(std::size_t)(n + at[k])]; dn += amp[k] * R[(std::size_t)(n + at[k])]; }
                a[(std::size_t)n] *= up / dn;
            }
        }
    }
    float loud = 0;
    for (float e : energy) loud = std::max(loud, e);
    if (loud < 1e-8f) {
        h.notes.clear();
        h.scores.clear();
        return h;
    }

    std::vector<Chroma> C((std::size_t)T), B((std::size_t)T);
    for (int t = 0; t < T; ++t) {
        C[(std::size_t)t].fill(0); B[(std::size_t)t].fill(0);
        for (int n = 0; n < kNotes; ++n) {
            const int m = n + kLow;
            const double v = h.notes[(std::size_t)t][(std::size_t)n];
            const double tr = std::clamp((m - 43) / 12.0, 0.0, 1.0) * std::clamp((92 - m) / 16.0, 0.0, 1.0);
            const double ba = std::clamp((57 - m) / 10.0, 0.0, 1.0);
            C[(std::size_t)t][(std::size_t)(m % 12)] += v * tr;
            B[(std::size_t)t][(std::size_t)(m % 12)] += v * ba;
        }
    }
    auto smooth = [&](std::vector<Chroma> &v, int r) {
        std::vector<Chroma> o((std::size_t)T);
        for (int t = 0; t < T; ++t)
            for (std::size_t k = 0; k < 12; ++k) {
                double s = 0, w = 0;
                for (int d = -r; d <= r; ++d) if (t + d >= 0 && t + d < T) { const double g = r + 1 - std::abs(d); s += g * v[(std::size_t)(t + d)][k]; w += g; }
                o[(std::size_t)t][k] = s / w;
            }
        v.swap(o);
    };
    smooth(C, 4); smooth(B, 4);

    auto &score = h.scores;
    score.assign((std::size_t)T, {});
    for (int t = 0; t < T; ++t) {
        const auto &c = C[(std::size_t)t], &ba = B[(std::size_t)t];
        double nn = 1e-12, bm = 1e-9;
        for (std::size_t k = 0; k < 12; ++k) { nn += c[k] * c[k]; bm = std::max(bm, ba[k]); }
        nn = std::sqrt(nn);
        for (int r = 0; r < 12; ++r)
            for (int q = 0; q < 8; ++q) {
                double s = 0;
                const auto &Q = kQualities[(std::size_t)q];
                for (int i : Q.notes) s += c[(std::size_t)((r + i) % 12)];
                s = s / nn / std::sqrt(double(Q.notes.size())) + Q.prior;
                double bass = ba[(std::size_t)r] / bm;
                for (std::size_t i = 1; i < Q.notes.size(); ++i) bass = std::max(bass, 0.5 * ba[(std::size_t)((r + Q.notes[i]) % 12)] / bm);
                score[(std::size_t)t][(std::size_t)(r * 8 + q)] = float(s + 0.12 * bass);
            }
        // Una sola nota (con sus octavas) no es un acorde.
        const bool single = *std::max_element(c.begin(), c.end()) / nn > 0.93;
        score[(std::size_t)t][kStates - 1] = single || energy[(std::size_t)t] < loud * 1e-5f ? 2.f : 0.72f;
    }

    // Tonalidad a partir de las notas y del bajo de toda la pieza (perfiles de Krumhansl-Kessler).
    static const double maj[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    static const double min[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    Chroma total{};
    for (int t = 0; t < T; ++t) for (std::size_t k = 0; k < 12; ++k) total[k] += C[(std::size_t)t][k] + 0.5 * B[(std::size_t)t][k];
    auto corr = [&](const double *p, int r) {
        double mx = 0, mp = 0, xy = 0, xx = 0, pp = 0;
        for (int k = 0; k < 12; ++k) { mx += total[(std::size_t)k] / 12; mp += p[k] / 12; }
        for (int k = 0; k < 12; ++k) { const double u = total[(std::size_t)((k + r) % 12)] - mx, v = p[k] - mp; xy += u * v; xx += u * u; pp += v * v; }
        return xy / std::sqrt(xx * pp + 1e-12);
    };
    double best = -2;
    for (int r = 0; r < 12; ++r) {
        if (const double s = corr(maj, r); s > best) { best = s; h.key = r; h.minor = false; }
        if (const double s = corr(min, r); s > best) { best = s; h.key = r; h.minor = true; }
    }
    // Ligera preferencia por los acordes de la tonalidad: decide empates, no impone nada.
    const int tonic = h.minor ? (h.key + 3) % 12 : h.key;
    bool scale[12] = {};
    for (int i : {0, 2, 4, 5, 7, 9, 11}) scale[(tonic + i) % 12] = true;
    auto &bias = h.bias;
    for (int r = 0; r < 12; ++r) for (int q = 0; q < 8; ++q) {
        bool in = true;
        for (int i : kQualities[(std::size_t)q].notes) in = in && scale[(r + i) % 12];
        bias[static_cast<std::size_t>(r * 8 + q)] = in ? 0.03f : 0.f;
    }

    const std::vector<float> one(static_cast<std::size_t>(T), 1.f);
    std::vector<double> edges(static_cast<std::size_t>(T) + 1);
    for (int t = 0; t <= T; ++t)
        edges[static_cast<std::size_t>(t)] = t == 0 ? 0 : t == T ? h.duration : std::min(h.duration, (t - 0.5) * h.hop);
    h.chords = decode(score, h.bias, one, edges);

    // Con los acordes ya hallados se afina la tonalidad: el tiempo que pasa en reposo sobre la tónica
    // (una séptima dominante no cuenta como reposo) deshace la confusión con la dominante.
    double rest[2][12] = {}, sounding = 1e-9;
    for (const auto &c : h.chords) {
        if (c.root < 0) continue;
        const double d = c.end - c.start;
        sounding += d;
        if (c.quality == 0 || c.quality == 3) rest[0][c.root] += d;
        if (c.quality == 1 || c.quality == 4) rest[1][c.root] += d;
    }
    best = -2;
    double fit[2][12];
    for (int r = 0; r < 12; ++r) {
        fit[0][r] = corr(maj, r) + 0.6 * rest[0][r] / sounding;
        fit[1][r] = corr(min, r) + 0.6 * rest[1][r] / sounding;
        if (fit[0][r] > best) { best = fit[0][r]; h.key = r; h.minor = false; }
        if (fit[1][r] > best) { best = fit[1][r]; h.key = r; h.minor = true; }
    }
    double second = -2;
    for (int m = 0; m < 2; ++m)
        for (int r = 0; r < 12; ++r)
            if (!(r == h.key && m == (h.minor ? 1 : 0))) second = std::max(second, fit[m][r]);
    h.keyConfidence = std::clamp((best - second) / 0.2, 0.0, 1.0);
    h.relativeClose = best - fit[h.minor ? 0 : 1][relativeKey(h.key, h.minor)] < 0.1;

    // Para mostrar notas: normaliza respecto a lo fuerte del archivo.
    std::vector<float> tops;
    for (const auto &f : h.notes) tops.push_back(*std::max_element(f.begin(), f.end()));
    std::nth_element(tops.begin(), tops.begin() + long(tops.size() * 9 / 10), tops.end());
    const float g = 1.f / std::max(1e-6f, tops[tops.size() * 9 / 10]);
    for (auto &f : h.notes) for (float &n : f) n = std::min(1.f, n * g);
    job.report(1.0);
    return h;
}

std::vector<Chord> Harmony::snapped(const std::vector<double>& times) const {
    if (scores.empty()) return chords;
    std::vector<double> edges{0};
    for (double t : times)
        if (t > edges.back() + 1e-3 && t < duration - 1e-3) edges.push_back(t);
    if (edges.size() < 2) return chords;
    edges.push_back(duration);
    std::vector<std::array<float, kStates>> units;
    std::vector<float> frames;
    std::vector<double> used{0};
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
        const auto first = static_cast<std::size_t>(std::max(0L, std::lround(edges[i] / hop)));
        const auto last = std::min(scores.size(), static_cast<std::size_t>(std::max(0L, std::lround(edges[i + 1] / hop))));
        std::array<float, kStates> sum{};
        float count = 0;
        for (auto t = first; t < last; ++t, ++count)
            for (std::size_t s = 0; s < sum.size(); ++s) sum[s] += scores[t][s];
        if (count == 0) { // tramo menor que un cuadro: se une al anterior
            if (!units.empty()) used.back() = edges[i + 1];
            continue;
        }
        units.push_back(sum);
        frames.push_back(count);
        used.push_back(edges[i + 1]);
    }
    return decode(units, bias, frames, used);
}

std::array<float, 128> Harmony::notesAt(double seconds) const {
    std::array<float, 128> out{};
    const long t = std::lround(seconds / (hop > 0 ? hop : 1));
    if (t >= 0 && t < static_cast<long>(notes.size()))
        std::copy(notes[static_cast<std::size_t>(t)].begin(), notes[static_cast<std::size_t>(t)].end(), out.begin() + kLow);
    return out;
}

} // namespace pipo
