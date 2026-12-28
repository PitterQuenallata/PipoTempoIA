#include "Controller.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>

#include "Export.h"
#include "Files.h"
#include "Text.h"
#include "pipo/SignalsmithStretcher.h"
#include "pipo/Bars.h"
#include "pipo/WavIO.h"

namespace pipoapp {
namespace {

constexpr double kTightness = 0.5;          // como la CLI
constexpr double kMaxSeconds = 20 * 60;     // memoria acotada
constexpr double kStemTolerance = 0.1;      // segundos

// Mensajes ya escritos para el usuario.
struct UserError : pipo::Error {
    explicit UserError(const juce::String& message) : pipo::Error(message.toStdString()) {}
};
struct ModelError : pipo::Error {
    using pipo::Error::Error;
};

// La red necesita cerca de 1 GB: dos instancias en el mismo programa se turnan.
std::timed_mutex& networkMutex() {
    static std::timed_mutex m;
    return m;
}

// Desfase (s) con el que los ataques de `stem` encajan claramente mejor en la cancion que sin desfase.
double misalignment(const pipo::AudioBuffer& song, const pipo::AudioBuffer& stem, const pipo::Job& job) {
    const auto a = pipo::computeOnsetEnvelope(song.mono(), song.sampleRate, job.slice(0.0, 0.5));
    const auto b = pipo::computeOnsetEnvelope(stem.mono(), stem.sampleRate, job.slice(0.5, 1.0));
    const auto n = static_cast<std::ptrdiff_t>(std::min(a.values.size(), b.values.size()));
    if (n < 100) return 0;
    double ea = 0, eb = 0;
    for (std::ptrdiff_t i = 0; i < n; ++i) {
        ea += static_cast<double>(a.values[static_cast<std::size_t>(i)]) * a.values[static_cast<std::size_t>(i)];
        eb += static_cast<double>(b.values[static_cast<std::size_t>(i)]) * b.values[static_cast<std::size_t>(i)];
    }
    if (ea <= 0 || eb <= 0) return 0; // sin ataques no se puede comprobar
    const auto range = static_cast<std::ptrdiff_t>(2.0 / a.hopSeconds);
    const auto near = static_cast<std::ptrdiff_t>(0.04 / a.hopSeconds);
    double best = 0, atZero = 0;
    std::ptrdiff_t bestLag = 0;
    for (std::ptrdiff_t lag = -range; lag <= range; ++lag) {
        if (lag % 64 == 0) job.check();
        double sum = 0;
        for (std::ptrdiff_t i = std::max<std::ptrdiff_t>(0, -lag); i < std::min(n, n - lag); ++i)
            sum += static_cast<double>(a.values[static_cast<std::size_t>(i)]) * b.values[static_cast<std::size_t>(i + lag)];
        const double r = sum / std::sqrt(ea * eb);
        if (std::abs(lag) <= near) atZero = std::max(atZero, r);
        if (r > best) best = r, bestLag = lag;
    }
    if (std::abs(bestLag) > near && best > 0.2 && best > 1.6 * atZero) return static_cast<double>(bestLag) * a.hopSeconds;
    return 0;
}

juce::File freshChild(const juce::File& folder, const juce::String& name) {
    const auto file = folder.getChildFile(name);
    return file.exists() ? file.getNonexistentSibling() : file;
}

void peaks(const pipo::AudioBuffer& audio, std::vector<float>& low, std::vector<float>& high) {
    const auto mono = audio.mono();
    for (std::size_t i = 0; i < mono.size(); i += SongData::kPeakBlock) {
        const auto end = std::min(mono.size(), i + SongData::kPeakBlock);
        const auto range = std::minmax_element(mono.begin() + static_cast<std::ptrdiff_t>(i),
                                               mono.begin() + static_cast<std::ptrdiff_t>(end));
        low.push_back(*range.first);
        high.push_back(*range.second);
    }
}

// Ataques: maximos de la envolvente, llevados al principio de la subida.
std::vector<double> findOnsets(const pipo::AudioBuffer& audio, const pipo::Job& job, std::vector<float>& strength) {
    const auto mono = audio.mono();
    const auto env = pipo::computeOnsetEnvelope(mono, audio.sampleRate, job);
    const auto& e = env.values;
    std::vector<double> out;
    for (std::size_t i = 2; i + 2 < e.size(); ++i) {
        if (e[i] < 0.7f || e[i] < e[i - 1] || e[i] < e[i + 1] || e[i] < e[i - 2] || e[i] < e[i + 2]) continue;
        const double t = static_cast<double>(i) * env.hopSeconds;
        const auto lo = static_cast<std::size_t>(std::max(0.0, (t - 0.02) * audio.sampleRate));
        const auto hi = std::min(mono.size(), static_cast<std::size_t>((t + 0.03) * audio.sampleRate));
        float peak = 0;
        for (auto k = lo; k < hi; ++k) peak = std::max(peak, std::abs(mono[k]));
        auto at = lo;
        while (at < hi && std::abs(mono[at]) < 0.25f * peak) ++at;
        const double onset = static_cast<double>(at) / audio.sampleRate;
        if (peak > 0.01f && (out.empty() || onset - out.back() > 0.03)) out.push_back(onset), strength.push_back(e[i]);
    }
    return out;
}

// El mismo trabajo (se puede cancelar) sin mover la barra de progreso.
pipo::Job quiet(const pipo::Job& job) {
    pipo::Job out;
    out.cancel = job.cancel;
    return out;
}

// Compases completados: donde (pulso de salida), cuanto ocupan y cuantos pulsos ganan o pierden.
struct Rearranged {
    const BarEntry* entry = nullptr;
    double at = 0, width = 0;
    int delta = 0;
};
std::vector<Rearranged> rearranged(const std::vector<BarEntry>& bars, const pipo::WarpPlan& plan, double total) {
    std::vector<Rearranged> out;
    const int size = plan.beatsPerBar;
    double taken = 0;
    for (const auto& e : bars) {
        const int delta = barDelta(e, size);
        if (delta == 0) continue;
        const double at = e.issue.start - plan.firstBeat + plan.leadBeats;
        const double width = e.manual ? std::max(0, -delta) : e.issue.beats;
        if (at < std::max(0.0, taken) || at + width > total) continue;
        out.push_back({&e, at, width, delta});
        taken = at + width;
    }
    return out;
}

// Pulsos de entrada que se anaden delante.
double countInsert(const EditedBeats& beats, const pipo::WarpPlan& plan, int countBars) {
    if (countBars <= 0) return 0;
    const int size = plan.beatsPerBar;
    // La anacrusa ya ocupa un compas delante del tiempo 1: cuenta como uno de la entrada.
    const double audible = beats.analysis.map.beatAt(beats.analysis.firstAudible) - plan.firstBeat + plan.leadBeats;
    const bool pickup = plan.leadBeats > 0 && plan.leadBeats <= size && audible > 0.05;
    return std::max(0.0, countBars * size - (pickup ? plan.leadBeats : 0.0));
}

// Copia el original alrededor de un golpe a su sitio exacto, solo dentro de [low, high).
void copyHit(pipo::AudioBuffer& output, const pipo::AudioBuffer& source, double fromSeconds, double toSeconds,
             double period, std::int64_t low, std::int64_t high) {
    const double sr = source.sampleRate;
    const auto frames = static_cast<std::int64_t>(output.frames()), input = static_cast<std::int64_t>(source.frames());
    const auto fade = static_cast<std::int64_t>(0.008 * sr), before = static_cast<std::int64_t>(0.012 * sr);
    const auto after = static_cast<std::int64_t>(std::min(0.04, 0.4 * period) * sr);
    const auto from = static_cast<std::int64_t>(std::llround(fromSeconds * sr)),
               to = static_cast<std::int64_t>(std::llround(toSeconds * sr));
    for (auto j = -before - fade; j < after + fade; ++j) {
        const auto o = to + j, i = from + j;
        if (o < std::max<std::int64_t>(0, low) || o >= std::min(frames, high)) continue;
        const float w = j < -before ? static_cast<float>(j + before + fade) / static_cast<float>(fade)
                        : j >= after ? static_cast<float>(after + fade - j) / static_cast<float>(fade)
                                     : 1.0f;
        for (std::size_t c = 0; c < output.channels.size(); ++c) {
            const float x = i >= 0 && i < input ? source.channels[c][static_cast<std::size_t>(i)] : 0.0f;
            auto& y = output.channels[c][static_cast<std::size_t>(o)];
            y = y * (1.0f - w) + x * w;
        }
    }
}

// Ventanas (en pulsos del mapa) que mueve cada audio jalado, y su correccion.
struct Bend {
    std::vector<std::pair<double, double>> knots;   // (pulso, segundos)
    std::vector<std::pair<double, double>> windows; // tramos que cambian
};
struct Pull {
    double beat = 0, offset = 0, unit = 1, at = 0;
};
Bend bendOf(std::vector<Pull> pulls) {
    std::sort(pulls.begin(), pulls.end(), [](const Pull& a, const Pull& b) { return a.beat < b.beat; });
    Bend out;
    for (std::size_t i = 0; i < pulls.size(); ++i) {
        const auto& p = pulls[i];
        const bool joinsBefore = i > 0 && p.beat - pulls[i - 1].beat < p.unit + pulls[i - 1].unit - 1e-6;
        const bool joinsAfter = i + 1 < pulls.size() && pulls[i + 1].beat - p.beat < p.unit + pulls[i + 1].unit - 1e-6;
        if (!joinsBefore && (out.knots.empty() || p.beat - p.unit > out.knots.back().first + 1e-6))
            out.knots.push_back({p.beat - p.unit, 0.0});
        out.knots.push_back({p.beat, p.offset});
        if (!joinsAfter) out.knots.push_back({p.beat + p.unit, 0.0});
    }
    for (std::size_t i = 0; i + 1 < out.knots.size(); ++i) {
        const auto [a, x] = out.knots[i];
        const auto [b, y] = out.knots[i + 1];
        if (std::abs(x) < 1e-9 && std::abs(y) < 1e-9) continue;
        if (!out.windows.empty() && a <= out.windows.back().second + 1e-6) out.windows.back().second = b;
        else out.windows.push_back({a, b});
    }
    return out;
}
// El mapa con esa correccion sigue avanzando con holgura en todas partes.
bool bendable(const pipo::TempoMap& map, const Bend& bend) {
    for (std::size_t i = 0; i + 1 < bend.knots.size(); ++i) {
        const auto [a, x] = bend.knots[i];
        const auto [b, y] = bend.knots[i + 1];
        const double length = map.timeAt(b) - map.timeAt(a), moved = length + y - x;
        if (!(length > 0 && moved > 0.45 * length && moved < 2.2 * length)) return false;
    }
    return true;
}

// Rehace solo las ventanas jaladas: fuera de [inicio - 22 ms, fin - 12 ms] el audio es el mismo, muestra a muestra.
void renderPulls(pipo::AudioBuffer& output, const pipo::AudioBuffer& source, const EditedBeats& beats,
                 const std::vector<FlexPin>& pulled, const pipo::WarpPlan& plan, const pipo::Job& job) {
    const auto& map = beats.analysis.map;
    const auto grid = plan.timeGrid();
    const double sr = source.sampleRate;
    const double offset = plan.leadBeats - plan.firstBeat;
    std::vector<Pull> pulls;
    for (const auto& f : pulled) pulls.push_back({map.beatAt(f.at), 0.0, f.unit, f.at});
    // Las ventanas salen de los golpes ya en su sitio (en el mapa jalado cada uno cae en su pulso).
    std::vector<std::pair<double, double>> windows;
    std::sort(pulls.begin(), pulls.end(), [](const Pull& a, const Pull& b) { return a.beat < b.beat; });
    for (const auto& p : pulls) {
        const double a = p.beat - p.unit, b = p.beat + p.unit;
        if (!windows.empty() && a <= windows.back().second + 1e-6) windows.back().second = std::max(windows.back().second, b);
        else windows.push_back({a, b});
    }
    const auto frames = static_cast<std::int64_t>(output.frames());
    const auto fade = static_cast<std::int64_t>(0.010 * sr), margin = static_cast<std::int64_t>(0.3 * sr);
    pipo::SignalsmithStretcher stretcher;
    for (const auto& [a, b] : windows) {
        job.check();
        const auto at = [&](double beat) { return static_cast<std::int64_t>(std::llround(grid.seconds(std::max(0.0, beat + offset)) * sr)); };
        const auto first = std::max<std::int64_t>(0, at(a) - static_cast<std::int64_t>(0.022 * sr));
        const auto last = std::min(frames, at(b) - static_cast<std::int64_t>(0.012 * sr));
        if (last - first <= 2 * fade) continue;
        const auto from = std::max<std::int64_t>(0, first - margin);
        const auto length = static_cast<std::size_t>(std::min(frames, last + margin) - from);
        const auto part = stretcher.warp(source, length, [&](double s) {
            return map.timeAt(grid.beat((static_cast<double>(from) + s) / sr) - offset) * sr;
        }, quiet(job));
        for (auto o = first; o < last; ++o) {
            float w = 1.0f;
            if (first > 0 && o - first < fade) w = static_cast<float>(o - first + 1) / static_cast<float>(fade + 1);
            if (last < frames && last - o <= fade) w = std::min(w, static_cast<float>(last - o) / static_cast<float>(fade + 1));
            for (std::size_t c = 0; c < output.channels.size(); ++c) {
                auto& y = output.channels[c][static_cast<std::size_t>(o)];
                y = y * (1.0f - w) + part.channels[c][static_cast<std::size_t>(o - from)] * w;
            }
        }
        // Los ataques colocados a mano, copiados tal cual en su sitio exacto.
        const auto place = [&](double time) {
            const double beat = map.beatAt(time) + offset;
            if (beat < a + offset - 1e-6 || beat > b + offset - 0.05) return;
            copyHit(output, source, time, grid.seconds(beat), 60.0 / grid.bpmAt(beat), first, last);
        };
        const auto& times = map.beatTimes();
        for (std::size_t k = 0; k < times.size(); ++k) {
            if (beats.anchor[k] < 0 && !(k < beats.placed.size() && beats.placed[k])) continue;
            const bool replaced = std::any_of(pulls.begin(), pulls.end(), [&](const Pull& p) {
                return std::abs(p.beat - static_cast<double>(k)) < 0.25;
            });
            if (!replaced) place(times[k]);
        }
        for (const auto& p : pulls) place(p.at);
    }
}

} // namespace

struct Controller::Cache {
    std::optional<pipo::Activations> activations; // solo la usa el hilo de trabajo
};

struct Controller::Base {
    juce::String key;
    pipo::WarpPlan plan;
    pipo::TempoMap map;
    std::shared_ptr<const pipo::AudioBuffer> audio;
    std::optional<pipo::Verification> verification;
    juce::Array<juce::File> stems;     // originales
    juce::Array<juce::File> stemCache; // ya estirados, en float
    juce::File folder;
    ~Base() {
        if (folder != juce::File()) folder.deleteRecursively();
    }
};

// La red se ejecuta una vez por cancion; la sesion se cierra al terminar para soltar su memoria.
class Controller::CachedModel : public pipo::ActivationModel {
public:
    CachedModel(Controller& owner, std::shared_ptr<Cache> cache) : owner_(owner), cache_(std::move(cache)) {}
    pipo::Activations run(const pipo::AudioBuffer& audio, const pipo::Job& job) override {
        if (!cache_->activations) {
            std::unique_lock lock(networkMutex(), std::defer_lock);
            while (!lock.try_lock_for(std::chrono::milliseconds(50))) job.check();
            std::unique_ptr<pipo::ActivationModel> model;
            try {
                model = pipo::makeBeatThisModel(toPath(owner_.config_.model));
                cache_->activations = model->run(audio, job);
            } catch (const pipo::Cancelled&) {
                throw;
            } catch (const pipo::Error& e) {
                if (juce::String::fromUTF8(e.what()).contains("modelo")) throw ModelError(e.what());
                throw;
            }
            ++owner_.networkRuns_;
        }
        job.report(1.0);
        return *cache_->activations;
    }

private:
    Controller& owner_;
    std::shared_ptr<Cache> cache_;
};

Controller::Controller(Config config)
    : config_(std::move(config)),
      cacheFolder_(config_.dataFolder.getChildFile("cache").getChildFile(juce::Uuid().toString())),
      cache_(std::make_shared<Cache>()),
      models_(config_.dataFolder.getChildFile("models"), config_.lyricsModel, config_.freeSpace),
      worker_([this] { run(); }),
      harmonyThread_([this] { runHarmony(); }),
      lyricsThread_([this] { runLyrics(); }) {
    // Restos de una sesion que no termino bien.
    for (const auto& old : config_.dataFolder.getChildFile("cache").findChildFiles(juce::File::findDirectories, false))
        if (juce::Time::getCurrentTime() - old.getLastModificationTime() > juce::RelativeTime::days(2)) old.deleteRecursively();
}

Controller::~Controller() {
    {
        const std::lock_guard lock(mutex_);
        quit_ = true;
        pending_.reset();
        if (cancel_) cancel_->store(true);
        harmonyPending_.reset();
        if (harmonyCancel_) harmonyCancel_->store(true);
        stopLyrics();
    }
    wake_.notify_all();
    harmonyWake_.notify_all();
    lyricsWake_.notify_all();
    worker_.join();
    harmonyThread_.join();
    lyricsThread_.join();
    base_.reset();
    cacheFolder_.deleteRecursively();
}

bool Controller::isAudioFile(const juce::File& file) {
    return file.hasFileExtension("wav;aif;aiff;mp3;flac");
}

double Controller::suggestedBpm(const AnalysisData& a) {
    return juce::jlimit(40.0, 240.0, std::round(a.analysis.medianBpm));
}

juce::String Controller::outputName(const juce::File& source, double bpm) {
    return source.getFileNameWithoutExtension() + " - " + bpmText(bpm) + " BPM.wav";
}

// --- Peticiones (hilo de la interfaz u otros) ---

void Controller::post(Task task) {
    if (cancel_) cancel_->store(true);
    state_.error.clear();
    pending_ = std::move(task);
    state_.busy = pending_->kind;
    progress_ = 0;
    wake_.notify_all();
}

void Controller::dropResult() {
    if (state_.busy == JobKind::process || state_.busy == JobKind::edit || state_.busy == JobKind::exporting) {
        if (cancel_) cancel_->store(true);
        pending_.reset();
        if (running_ == JobKind::none) state_.busy = JobKind::none;
    }
    state_.result.reset();
    player_.setUseResult(false);
}

void Controller::loadSong(const juce::File& file) {
    const std::lock_guard lock(mutex_);
    startSong(file);
}

void Controller::startSong(const juce::File& file) {
    player_.setPlaying(false);
    player_.setUseResult(false);
    player_.setData(nullptr);
    player_.rewind();
    const bool float32 = state_.settings.float32;
    // Una descarga no depende de la cancion; sacar la letra, si.
    const bool downloading = state_.lyricsJob == LyricsJob::downloading || state_.lyricsJob == LyricsJob::installing;
    const auto lyricsJob = downloading ? state_.lyricsJob : LyricsJob::none;
    if (!downloading) stopLyrics();
    state_ = {};
    beatsBase_.reset();
    plan_.reset();
    state_.lyricsJob = lyricsJob;
    state_.settings.float32 = float32;
    harmonyPending_.reset();
    if (harmonyCancel_) harmonyCancel_->store(true);
    state_.songFile = file;
    cache_ = std::make_shared<Cache>();
    base_.reset();
    undo_.clear();
    redo_.clear();
    post({JobKind::load, file, {}});
    changed();
}

void Controller::analyse() {
    const std::lock_guard lock(mutex_);
    if (state_.busy != JobKind::none || state_.songFile == juce::File()) return;
    post(state_.song ? Task{JobKind::analyse, {}, {}} : Task{JobKind::load, state_.songFile, {}});
    changed();
}

void Controller::addStems(const juce::Array<juce::File>& files) {
    const std::lock_guard lock(mutex_);
    if (!state_.song || (state_.busy != JobKind::none && state_.busy != JobKind::stems)) return;
    juce::Array<juce::File> added;
    for (const auto& f : files)
        if (f != state_.songFile && !state_.stems.contains(f) && !f.isAChildOf(rendersFolder())) added.addIfNotAlreadyThere(f);
    if (added.isEmpty()) return;
    post({JobKind::stems, {}, added});
    changed();
}

// --- Documento, historial y resultado ---

Controller::Document Controller::document() const {
    const auto& s = state_.settings;
    return {s.targetBpm,  s.beatsPerBar,  s.downbeatOffset, state_.beatEdits,  state_.clips,
            state_.stems, s.metre,        s.completeBars,   s.countBars,       s.countClicks,
            state_.barChoices, state_.sectionChoices, state_.dismissed, state_.lyrics, s.respectChanges};
}

juce::String Controller::timingKey() const {
    juce::String key;
    key << juce::String(state_.settings.targetBpm, 6) << "|" << state_.settings.beatsPerBar << "|"
        << state_.settings.downbeatOffset << "|" << (state_.analysis ? juce::String(state_.analysis->referenceBpm, 6) : juce::String())
        << "|";
    auto counted = state_.beatEdits;
    counted.flex.clear(); // lo jalado no obliga a volver a estirar la cancion
    key << editsToString(counted, {});
    for (const auto& s : state_.stems) key << "|" << s.getFullPathName();
    // Lo que sigue a '#' solo cambia el mapa: el resultado se puede rehacer solo.
    key << "#";
    if (state_.settings.respectChanges) key << "r";
    for (const auto& c : state_.sectionChoices)
        key << juce::String(c.id, 3) << (c.metre ? "m" : "t") << juce::String(c.from, 3) << "," << juce::String(c.to, 3) << ","
            << c.mode << "," << c.bpm << "," << static_cast<int>(c.added) << static_cast<int>(c.removed) << "," << c.sign << ";";
    return key;
}

void Controller::rebuild(const Document& doc) {
    const bool beatsChanged = !(doc.beats == state_.beatEdits) || doc.beatsPerBar != state_.settings.beatsPerBar ||
                              doc.completeBars != state_.settings.completeBars || !(doc.barChoices == state_.barChoices) ||
                              doc.metre != state_.settings.metre || !state_.beats;
    state_.settings.targetBpm = doc.targetBpm;
    state_.settings.beatsPerBar = doc.beatsPerBar;
    state_.settings.downbeatOffset = doc.downbeatOffset;
    state_.settings.metre = doc.metre;
    state_.settings.completeBars = doc.completeBars;
    state_.settings.countBars = doc.countBars;
    state_.settings.respectChanges = doc.respectChanges;
    state_.sectionChoices = doc.sectionChoices;
    state_.settings.countClicks = doc.countClicks;
    state_.beatEdits = doc.beats;
    state_.clips = doc.clips;
    state_.stems = doc.stems;
    state_.barChoices = doc.barChoices;
    state_.dismissed = doc.dismissed;
    state_.lyrics = doc.lyrics;
    if (state_.analysis && beatsChanged) updateBeats();
    updateGrid();
}

int barDelta(const BarEntry& e, int size) {
    const auto kind = e.issue.kind;
    if (e.action == 0 || e.overlap || kind == pipo::BarIssue::Kind::slip || kind == pipo::BarIssue::Kind::unclear) return 0;
    if (e.manual) return e.action == 1 ? -e.issue.beats : e.issue.beats;
    if (e.action == 1) return e.issue.beats < size ? -e.issue.beats : size - e.issue.beats;
    return size - e.issue.beats % size;
}

namespace {
int nearestBeat(const std::vector<double>& times, double time) {
    const auto it = std::lower_bound(times.begin(), times.end(), time);
    auto i = static_cast<int>(it - times.begin());
    if (i > 0 && (it == times.end() || time - times[static_cast<std::size_t>(i - 1)] < *it - time)) --i;
    return i;
}
} // namespace

// Pulsos con las correcciones de la persona y, si se pide, los errores de numeracion ya resueltos.
void Controller::updateBeats() {
    auto edited = std::make_shared<EditedBeats>(applyBeatEdits(state_.analysis->analysis, state_.beatEdits));
    // El compas estimado puede ser mas corto que el que marco la red: la rejilla lo sigue.
    if (const int bar = state_.analysis->metre.beatsPerBar;
        !state_.analysis->classic && state_.settings.beatsPerBar <= 0 && bar != state_.analysis->analysis.beatsPerBar) {
        std::vector<double> q;
        for (const auto& b : edited->analysis.tracking.beats) q.push_back(std::max(0.0, b.downbeat));
        const auto bars = pipo::estimateBars(q, bar);
        edited->analysis.beatsPerBar = bar;
        edited->analysis.barPhase = bars.phase;
        edited->analysis.barConfidence = bars.confidence;
    }
    auto metre = state_.analysis->metre;
    state_.recounts.clear();
    state_.unsure.clear();
    if (!state_.analysis->classic) { // los primeros tiempos fiables mandan sobre el conteo
        const int size = state_.settings.beatsPerBar > 0 ? state_.settings.beatsPerBar : edited->analysis.beatsPerBar;
        std::vector<bool> locked(edited->anchor.size(), false);
        const auto& times = edited->analysis.map.beatTimes();
        for (std::size_t i = 0; i < locked.size(); ++i) {
            locked[i] = edited->anchor[i] >= 0;
            for (double t : state_.beatEdits.removed) locked[i] = locked[i] || std::abs(times[i] - t) < 0.3;
        }
        auto found = pipo::anchorBars(edited->analysis, size, locked);
        state_.recounts = found.recounts;
        state_.unsure = found.doubts;
        if (!found.source.empty()) {
            const auto key = edited->key;
            const auto anchor = edited->anchor;
            edited->key.clear();
            edited->anchor.clear();
            for (int i : found.source) {
                edited->key.push_back(i >= 0 ? key[static_cast<std::size_t>(i)] : -1.0);
                edited->anchor.push_back(i >= 0 ? anchor[static_cast<std::size_t>(i)] : -1);
            }
        }
    }
    if (state_.settings.metre > 0) pipo::applyMetre(metre, static_cast<pipo::Metre>(state_.settings.metre));
    else if (state_.settings.beatsPerBar > 0) metre.beatsPerBar = state_.settings.beatsPerBar;
    state_.metre = metre;

    const int size = state_.settings.beatsPerBar > 0 ? state_.settings.beatsPerBar : edited->analysis.beatsPerBar;
    state_.bars.clear();
    if (state_.settings.completeBars) {
        // Solo se aplica por si sola la numeracion (no toca el audio). Cortar o repetir, nunca.
        const auto choice = [&](const pipo::BarIssue& issue, int recommended, bool automatic) {
            BarEntry e{issue, automatic ? recommended : 0, recommended, false, false, false, issue.time};
            for (const auto& c : state_.barChoices) {
                if (c.beats > 0 || std::abs(c.time - issue.time) >= 0.1) continue;
                if (c.decided) e.action = c.action, e.chosen = true;
                if (c.at >= 0) {
                    const auto& times = edited->analysis.map.beatTimes();
                    e.issue.start = nearestBeat(times, c.at);
                    e.issue.time = times[static_cast<std::size_t>(e.issue.start)];
                }
            }
            return e;
        };
        // 1. Errores del detector: solo cambia la numeracion. Nunca donde hay marcadores de la persona.
        std::vector<pipo::BarIssue> slips;
        // Lo que ya se volvio a contar entre primeros tiempos fiables no se propone cortar.
        const auto recounted = [&](const pipo::BarIssue& issue) {
            return std::any_of(state_.recounts.begin(), state_.recounts.end(), [&](const pipo::Recount& r) {
                return r.kind != pipo::Recount::Kind::unclear && issue.time > r.from - 0.3 && issue.time < r.to - 0.3;
            });
        };
        for (const auto& issue : pipo::findBarIssues(edited->analysis, size).issues) {
            if (issue.kind != pipo::BarIssue::Kind::slip || recounted(issue)) continue;
            bool fixedByHand = false;
            for (int i = issue.start; i <= issue.start + issue.counted && i < static_cast<int>(edited->anchor.size()); ++i)
                fixedByHand = fixedByHand || edited->anchor[static_cast<std::size_t>(i)] >= 0;
            if (fixedByHand) continue;
            auto e = choice(issue, 1, issue.confidence >= pipo::kAutoBarConfidence);
            e.issue = issue; // la numeracion no se mueve
            state_.bars.push_back(e);
            if (e.action != 0) slips.push_back(issue);
        }
        if (!slips.empty()) {
            std::vector<int> source;
            const auto key = edited->key;
            const auto anchor = edited->anchor;
            edited->analysis = pipo::renumberBars(edited->analysis, slips, source);
            edited->key.clear();
            edited->anchor.clear();
            for (int i : source) {
                edited->key.push_back(i >= 0 ? key[static_cast<std::size_t>(i)] : -1.0);
                edited->anchor.push_back(i >= 0 ? anchor[static_cast<std::size_t>(i)] : -1);
            }
        }
        // 2. Compases de verdad cortos o largos.
        const auto report = pipo::findBarIssues(edited->analysis, size);
        for (const auto& issue : report.issues) {
            if (issue.kind == pipo::BarIssue::Kind::slip || recounted(issue)) continue;
            const bool unclear = issue.kind == pipo::BarIssue::Kind::unclear;
            auto e = choice(issue, unclear ? 0 : pipo::preferCut(issue.beats, size) ? 1 : 2, false);
            if (unclear) e.action = 0;
            state_.bars.push_back(e);
        }
        edited->barStarts = report.starts;
        for (const auto& c : state_.barChoices) { // cambios propios
            if (c.beats <= 0 || c.action == 0) continue;
            const auto& times = edited->analysis.map.beatTimes();
            pipo::BarIssue issue;
            issue.kind = c.action == 1 ? pipo::BarIssue::Kind::longBar : pipo::BarIssue::Kind::shortBar;
            issue.start = nearestBeat(times, c.at >= 0 ? c.at : c.time);
            issue.time = times[static_cast<std::size_t>(issue.start)];
            issue.beats = std::min(c.beats, size);
            state_.bars.push_back({issue, c.action, c.action, true, true, false, c.time});
        }
        std::sort(state_.bars.begin(), state_.bars.end(),
                  [](const BarEntry& a, const BarEntry& b) { return a.issue.start < b.issue.start; });
        int taken = 0; // dos cambios no pueden tocar el mismo tramo
        for (auto& e : state_.bars) {
            const int delta = barDelta(e, size);
            if (delta == 0) continue;
            if (e.issue.start < taken) {
                e.overlap = true;
                continue;
            }
            taken = e.issue.start + (e.manual ? std::max(1, -delta) : std::max(1, e.issue.beats));
        }
    }
    state_.beats = edited;
    beatsBase_ = edited;
}

void Controller::snapChords() {
    if (!state_.harmony) {
        state_.chords.reset();
        return;
    }
    state_.chords = std::make_shared<const std::vector<pipo::Chord>>(
        state_.beats ? state_.harmony->snapped(state_.beats->analysis.map.beatTimes()) : state_.harmony->chords);
}

void Controller::requestHarmony() {
    if (!state_.song || state_.harmony) return;
    if (harmonyCancel_) harmonyCancel_->store(true);
    harmonyPending_ = state_.song;
    state_.harmonyBusy = true;
    harmonyWake_.notify_all();
    changed();
}

// Los acordes van aparte: el tempo aparece antes y se puede procesar mientras tanto.
void Controller::runHarmony() {
    for (;;) {
        std::shared_ptr<const SongData> song;
        std::shared_ptr<std::atomic<bool>> cancel;
        {
            std::unique_lock lock(mutex_);
            harmonyWake_.wait(lock, [this] { return quit_ || harmonyPending_; });
            if (quit_) return;
            song = std::move(harmonyPending_);
            harmonyPending_.reset();
            cancel = harmonyCancel_ = std::make_shared<std::atomic<bool>>(false);
            harmonyRunning_ = true;
        }
        std::shared_ptr<const pipo::Harmony> found;
        try {
            pipo::Job job;
            job.cancel = cancel.get();
            found = std::make_shared<const pipo::Harmony>(pipo::analyzeHarmony(*song->audio, job));
        } catch (const std::exception&) { // sin acordes; el resto funciona igual
        }
        {
            const std::lock_guard lock(mutex_);
            harmonyRunning_ = false;
            if (!cancel->load() && state_.song == song) {
                state_.harmony = found;
                state_.harmonyBusy = false;
                snapChords();
                changed();
            }
        }
        idle_.notify_all();
    }
}

// El resultado se rehace solo si el calculo pesado ya esta hecho (recortes, formato, deshacer);
// si cambia el tempo o los beats, hay que volver a pulsar Procesar.
void Controller::refreshResult() {
    keepView_ = true; // rehacer tras un cambio no mueve a la persona de vista
    if (base_ && base_->key == timingKey() && state_.busy != JobKind::load && state_.busy != JobKind::analyse &&
        state_.busy != JobKind::retrack && state_.busy != JobKind::stems)
        post({JobKind::edit, {}, {}});
    else if (base_ && state_.result && state_.busy != JobKind::load && state_.busy != JobKind::analyse &&
             state_.busy != JobKind::retrack && state_.busy != JobKind::stems &&
             base_->key.upToFirstOccurrenceOf("#", false, false) == timingKey().upToFirstOccurrenceOf("#", false, false))
        post({JobKind::process, {}, {}}); // solo cambian los tramos: se procesa de nuevo sin pedirlo
    else if (!base_ || base_->key != timingKey())
        dropResult();
    publishPreview();
}

juce::String Controller::describe(const Document& a, const Document& b) {
    if (a.beats.flex != b.beats.flex)
        return tx(b.beats.flex.size() < a.beats.flex.size() ? "soltar audio jalado" : "jalar audio a la rejilla");
    if (a.beats.bars != b.beats.bars) {
        if (b.beats.bars.size() < a.beats.bars.size()) return tx("soltar un compás");
        const BarEdit* last = b.beats.bars.empty() ? nullptr : &b.beats.bars.back();
        for (std::size_t i = 0; i < a.beats.bars.size(); ++i)
            if (!(a.beats.bars[i] == b.beats.bars[i])) last = &b.beats.bars[i];
        if (!last) return tx("corregir un compás");
        switch (last->type) {
            case BarEdit::Type::move: return tx("mover el 1");
            case BarEdit::Type::shift:
                return tx(last->amount > 0 ? "poner el 1 un tiempo después" : "poner el 1 un tiempo antes");
            case BarEdit::Type::count: return tx(last->amount > 0 ? "añadir un tiempo" : "quitar un tiempo");
            case BarEdit::Type::passage: return tx("marcar el 1 a mano");
        }
    }
    if (!(a.beats == b.beats)) return tx("corregir pulsos");
    if (a.respectChanges != b.respectChanges) return tx(b.respectChanges ? "respetar los cambios" : "volver a tempo fijo");
    if (a.targetBpm != b.targetBpm) return tx("cambiar el BPM");
    if (a.clips != b.clips) return tx("editar el resultado");
    if (a.barChoices != b.barChoices) return tx("arreglar un compás");
    if (a.sectionChoices != b.sectionChoices) return tx("cambiar un tramo");
    if (a.dismissed != b.dismissed) return tx("quitar un aviso");
    if (a.lyrics != b.lyrics) return tx("cambiar la letra");
    if (a.countBars != b.countBars) return tx("cambiar la entrada");
    if (a.countClicks != b.countClicks) return tx("cambiar los clics de la entrada");
    if (a.stems != b.stems) return tx("cambiar las pistas");
    if (a.metre != b.metre || a.beatsPerBar != b.beatsPerBar) return tx("cambiar el compás");
    if (a.downbeatOffset != b.downbeatOffset) return tx("mover el 1 de toda la canción");
    return tx("el último cambio");
}

bool Controller::commit(const Document& next, bool remember) {
    const auto before = document();
    if (next == before) return true;
    auto cosmetic = before; // solo cambian los avisos descartados o la letra: el audio es el mismo
    cosmetic.dismissed = next.dismissed;
    cosmetic.lyrics = next.lyrics;
    try {
        rebuild(next);
    } catch (const pipo::Error&) {
        state_.beats.reset();
        beatsBase_.reset();
        rebuild(before);
        state_.error = tx("No se puede hacer ese cambio: quedarían muy pocos pulsos.");
        changed();
        return false;
    }
    if (remember) {
        undo_.push_back(before);
        if (undo_.size() > 500) undo_.erase(undo_.begin());
        redo_.clear();
    }
    state_.error.clear();
    if (!(next == cosmetic)) refreshResult();
    // Cargando o analizando, el propio trabajo lo tiene en cuenta; con stems, se hara al procesar.
    if (needsRetrack() && state_.busy != JobKind::load && state_.busy != JobKind::analyse && state_.busy != JobKind::stems)
        post({JobKind::retrack, {}, {}});
    changed();
    return true;
}

void Controller::undo() {
    const std::lock_guard lock(mutex_);
    if (undo_.empty()) return;
    const auto current = document(), previous = undo_.back();
    if (current.lyrics != previous.lyrics) state_.lyricsNotice.clear();
    if (commit(previous, false)) {
        undo_.pop_back();
        redo_.push_back(current);
    }
    changed();
}

void Controller::redo() {
    const std::lock_guard lock(mutex_);
    if (redo_.empty()) return;
    const auto current = document(), next = redo_.back();
    if (current.lyrics != next.lyrics) state_.lyricsNotice.clear();
    if (commit(next, false)) {
        redo_.pop_back();
        undo_.push_back(current);
    }
    changed();
}

void Controller::restoreAll() {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.beats = {};
    next.clips.clear();
    next.downbeatOffset = 0;
    next.beatsPerBar = pipo::kAutoBeatsPerBar;
    next.metre = 0;
    next.barChoices.clear();
    next.sectionChoices.clear();
    next.dismissed.clear();
    next.completeBars = true;
    next.countBars = 2;
    next.countClicks = false;
    next.respectChanges = false;
    commit(next);
}

void Controller::clearStems() {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.stems.clear();
    commit(next);
}

bool Controller::needsRetrack() const {
    const auto& a = state_.analysis;
    const double target = state_.settings.targetBpm;
    if (!a || target <= 0 || a->referenceBpm == target) return false;
    return std::llround(std::log2(target / a->analysis.medianBpm)) != 0;
}

bool Controller::setTargetBpm(double bpm) {
    if (!(bpm >= 40.0 && bpm <= 240.0)) return false;
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.targetBpm = bpm;
    return commit(next);
}

void Controller::setBeatsPerBar(int beats) {
    if (beats != pipo::kAutoBeatsPerBar && (beats < 1 || beats > 32)) return;
    const std::lock_guard lock(mutex_);
    auto next = document();
    if (next.beatsPerBar == beats && next.metre == 0) return;
    next.metre = 0;
    next.beatsPerBar = beats;
    next.downbeatOffset = 0;
    commit(next);
}

void Controller::shiftDownbeat(int beats) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats) return;
    auto next = document();
    if (next.beats.one >= 0) { // el 1 elegido a mano se desplaza
        const auto& times = state_.beats->analysis.map.beatTimes();
        const int index = juce::jlimit(0, static_cast<int>(times.size()) - 1, state_.beats->indexNear(next.beats.one) + beats);
        next.beats.one = times[static_cast<std::size_t>(index)];
    } else {
        const int size = state_.grid.beatsPerBar;
        int offset = ((next.downbeatOffset + beats) % size + size) % size;
        if (offset > size / 2) offset -= size;
        next.downbeatOffset = offset;
    }
    commit(next);
}

// --- Correccion de beats ---

bool Controller::moveBeat(int index, double time) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats || !state_.song) return false;
    const auto& times = state_.beats->analysis.map.beatTimes();
    if (index < 0 || index >= static_cast<int>(times.size())) return false;
    const auto i = static_cast<std::size_t>(index);
    const double low = i > 0 ? times[i - 1] + 0.06 : 0.0;
    const double high = i + 1 < times.size() ? times[i + 1] - 0.06 : state_.song->audio->duration();
    if (high <= low) return false;
    time = juce::jlimit(low, high, time);
    auto next = document();
    const int anchor = state_.beats->anchor[i];
    Anchor moved{time, state_.beats->key[i]};
    if (anchor >= 0) {
        moved.origin = next.beats.anchors[static_cast<std::size_t>(anchor)].origin;
        next.beats.anchors.erase(next.beats.anchors.begin() + anchor);
    } else {
        next.beats.removed.push_back(state_.beats->key[i]);
    }
    next.beats.anchors.push_back(moved);
    std::sort(next.beats.anchors.begin(), next.beats.anchors.end(),
              [](const Anchor& a, const Anchor& b) { return a.time < b.time; });
    if (next.beats.one >= 0 && state_.beats->indexNear(next.beats.one) == index) next.beats.one = time;
    return commit(next);
}

bool Controller::addBeat(double time) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats || !state_.song || !(time >= 0 && time <= state_.song->audio->duration())) return false;
    const auto& times = state_.beats->analysis.map.beatTimes();
    if (const int near = state_.beats->indexNear(time); near >= 0 && std::abs(times[static_cast<std::size_t>(near)] - time) < 0.1)
        return false;
    auto next = document();
    next.beats.anchors.push_back({time, -1});
    std::sort(next.beats.anchors.begin(), next.beats.anchors.end(),
              [](const Anchor& a, const Anchor& b) { return a.time < b.time; });
    return commit(next);
}

bool Controller::deleteBeat(int index) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats || index < 0 || index >= static_cast<int>(state_.beats->key.size())) return false;
    const auto i = static_cast<std::size_t>(index);
    auto next = document();
    if (const int anchor = state_.beats->anchor[i]; anchor >= 0)
        next.beats.anchors.erase(next.beats.anchors.begin() + anchor);
    else
        next.beats.removed.push_back(state_.beats->key[i]);
    return commit(next);
}

bool Controller::resetBeat(int index) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats || index < 0 || index >= static_cast<int>(state_.beats->key.size())) return false;
    const int anchor = state_.beats->anchor[static_cast<std::size_t>(index)];
    if (anchor < 0) return false;
    auto next = document();
    const double origin = next.beats.anchors[static_cast<std::size_t>(anchor)].origin;
    next.beats.anchors.erase(next.beats.anchors.begin() + anchor);
    auto& removed = next.beats.removed;
    removed.erase(std::remove_if(removed.begin(), removed.end(), [&](double t) { return std::abs(t - origin) < 1e-6; }), removed.end());
    return commit(next);
}

void Controller::setOne(int index) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats) return;
    const auto& times = state_.beats->analysis.map.beatTimes();
    if (index < 0 || index >= static_cast<int>(times.size())) return;
    auto next = document();
    next.beats.one = times[static_cast<std::size_t>(index)];
    next.downbeatOffset = 0;
    commit(next);
}

void Controller::resetBeats() {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.beats = {};
    commit(next);
}

double Controller::snapToOnset(double time, double window) const {
    const std::lock_guard lock(mutex_);
    if (!state_.song) return time;
    const auto& onsets = state_.song->onsets;
    double best = time, distance = window;
    for (auto it = std::lower_bound(onsets.begin(), onsets.end(), time - window); it != onsets.end() && *it <= time + window; ++it)
        if (std::abs(*it - time) < distance) distance = std::abs(*it - time), best = *it;
    return best;
}

bool Controller::addClip(const ClipOp& op) {
    const std::lock_guard lock(mutex_);
    if (!state_.result || !(op.to > op.from)) return false;
    auto next = document();
    next.clips.push_back(op);
    const auto timeline = Timeline::build(next.clips, state_.result->plan.timeGrid(),
                                          static_cast<double>(state_.result->plan.outputFrames) / state_.song->audio->sampleRate,
                                          state_.result->pieces);
    double left = 0;
    for (const auto& s : timeline.segments) left += s.length;
    if (!timeline.segments.empty() && left < 1.0) {
        state_.error = tx("No se puede: casi no quedaría canción.");
        changed();
        return false;
    }
    return commit(next);
}

void Controller::markDragged() {
    const std::lock_guard lock(mutex_);
    dragged_ = true;
}

void Controller::setFloat32(bool use) {
    const std::lock_guard lock(mutex_);
    if (state_.settings.float32 == use) return;
    state_.settings.float32 = use;
    if (state_.busy == JobKind::process || state_.busy == JobKind::edit || state_.result) {
        state_.result.reset();
        post({JobKind::edit, {}, {}});
        publishPreview();
    }
    changed();
}

void Controller::setMetre(int metre) {
    if (metre < 0 || metre > 4) return;
    const std::lock_guard lock(mutex_);
    auto next = document();
    if (next.metre == metre && (metre != 0 || next.beatsPerBar == pipo::kAutoBeatsPerBar)) return;
    next.metre = metre;
    next.downbeatOffset = 0;
    next.beatsPerBar = pipo::kAutoBeatsPerBar;
    if (metre != 0) {
        auto estimate = state_.analysis ? state_.analysis->metre : pipo::MetreEstimate{};
        pipo::applyMetre(estimate, static_cast<pipo::Metre>(metre));
        next.beatsPerBar = estimate.beatsPerBar;
    }
    commit(next);
}

void Controller::setCompleteBars(bool on) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.completeBars = on;
    commit(next);
}

void Controller::setCountIn(int bars) {
    if (bars < 0 || bars > 2) return;
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.countBars = bars;
    commit(next);
}

void Controller::setCountClicks(bool on) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.countClicks = on;
    commit(next);
}

namespace {
// La decision guardada de una propuesta o cambio, o una nueva para `entry`.
BarChoice& choiceFor(std::vector<BarChoice>& list, const BarEntry& entry) {
    for (auto& c : list)
        if ((c.beats > 0) == entry.manual && std::abs(c.time - entry.id) < (entry.manual ? 1e-6 : 0.1)) return c;
    list.push_back({entry.id, entry.action, entry.chosen});
    return list.back();
}
} // namespace

void Controller::setBarAction(double id, int action) {
    if (action < 0 || action > 2) return;
    const std::lock_guard lock(mutex_);
    for (const auto& e : state_.bars) {
        if (std::abs(e.id - id) > 1e-6) continue;
        auto next = document();
        auto& c = choiceFor(next.barChoices, e);
        c.action = action;
        c.decided = true;
        if (e.manual && action == 0)
            next.barChoices.erase(next.barChoices.begin() + (&c - next.barChoices.data()));
        commit(next);
        return;
    }
}

void Controller::acceptAllBars() {
    const std::lock_guard lock(mutex_);
    auto next = document();
    for (const auto& e : state_.bars) {
        if (e.manual || e.chosen || e.action != 0 || e.recommended == 0 || e.issue.kind == pipo::BarIssue::Kind::slip) continue;
        auto& c = choiceFor(next.barChoices, e);
        c.action = e.recommended;
        c.decided = true;
    }
    commit(next);
}

void Controller::moveBarFix(double id, int beat) {
    const std::lock_guard lock(mutex_);
    if (!state_.beats) return;
    const auto& times = state_.beats->analysis.map.beatTimes();
    if (beat < 0 || beat >= static_cast<int>(times.size())) return;
    for (const auto& e : state_.bars) {
        if (std::abs(e.id - id) > 1e-6 || e.issue.kind == pipo::BarIssue::Kind::slip) continue;
        auto next = document();
        choiceFor(next.barChoices, e).at = times[static_cast<std::size_t>(beat)];
        commit(next);
        return;
    }
}

void Controller::addBarFix(int beat, int action, int beats) {
    if (action < 1 || action > 2 || beats < 1) return;
    const std::lock_guard lock(mutex_);
    if (!state_.beats) return;
    const auto& times = state_.beats->analysis.map.beatTimes();
    if (beat < 0 || beat >= static_cast<int>(times.size())) return;
    const double time = times[static_cast<std::size_t>(beat)];
    auto next = document();
    next.completeBars = true;
    auto& list = next.barChoices;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const BarChoice& c) { return c.beats > 0 && std::abs(c.time - time) < 0.05; }),
               list.end());
    list.push_back({time, action, true, -1, beats});
    commit(next);
}

void Controller::dismissDoubt(double from, double to) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.dismissed.push_back({from, to});
    commit(next);
}

void Controller::setDisplayShift(int transpose, int capo) {
    const std::lock_guard lock(mutex_);
    state_.transpose = juce::jlimit(-11, 11, transpose);
    state_.capo = juce::jlimit(0, 11, capo);
    changed();
}

void Controller::process(bool keepView) {
    const std::lock_guard lock(mutex_);
    if (!state_.analysis || (state_.busy != JobKind::none && state_.busy != JobKind::retrack)) return;
    keepView_ = keepView;
    if (state_.settings.targetBpm <= 0) {
        state_.settings.targetBpm = suggestedBpm(*state_.analysis);
        updateGrid();
    }
    post({JobKind::process, {}, {}});
    changed();
}

void Controller::exportTo(const juce::File& destination) {
    const std::lock_guard lock(mutex_);
    if (!state_.result || state_.busy != JobKind::none) return;
    post({JobKind::exporting, destination, {}});
    changed();
}

void Controller::cancel() {
    const std::lock_guard lock(mutex_);
    if (cancel_) cancel_->store(true);
    pending_.reset();
    if (running_ == JobKind::none) state_.busy = JobKind::none;
    idle_.notify_all();
    changed();
}

Snapshot Controller::snapshot() const {
    const std::lock_guard lock(mutex_);
    auto copy = state_;
    copy.lyricsModel = models_.ready();
    copy.lyricsPartial = copy.lyricsModel ? 0 : models_.partialBytes();
    copy.lyricsAvailable = builtWithWhisper() || config_.transcriber != nullptr;
    copy.canUndo = !undo_.empty();
    copy.canRedo = !redo_.empty();
    if (copy.canUndo) copy.undoName = describe(undo_.back(), document());
    if (copy.canRedo) copy.redoName = describe(document(), redo_.back());
    return copy;
}

bool Controller::waitForIdle(int milliseconds) const {
    std::unique_lock lock(mutex_);
    return idle_.wait_for(lock, std::chrono::milliseconds(milliseconds),
                          [this] {
                              return !pending_ && running_ == JobKind::none && !harmonyPending_ && !harmonyRunning_ &&
                                     !lyricsPending_ && !lyricsRunning_;
                          });
}

// --- Estado ---

juce::String Controller::saveState() const {
    const std::lock_guard lock(mutex_);
    juce::XmlElement xml("pipoTempoIA");
    xml.setAttribute("version", 3);
    xml.setAttribute("metre", state_.settings.metre);
    xml.setAttribute("completeBars", state_.settings.completeBars);
    xml.setAttribute("countIn", state_.settings.countBars > 0);
    xml.setAttribute("countBars", state_.settings.countBars);
    for (const auto& s : state_.sectionChoices) {
        auto* e = xml.createNewChildElement("section");
        e->setAttribute("id", s.id);
        e->setAttribute("metre", s.metre);
        e->setAttribute("from", s.from);
        e->setAttribute("to", s.to);
        e->setAttribute("mode", s.mode);
        e->setAttribute("bpm", s.bpm);
        e->setAttribute("added", s.added);
        e->setAttribute("removed", s.removed);
        if (s.sign != 0) e->setAttribute("sign", s.sign);
    }
    xml.setAttribute("countClicks", state_.settings.countClicks);
    if (state_.settings.respectChanges) xml.setAttribute("respect", true);
    xml.setAttribute("transpose", state_.transpose);
    xml.setAttribute("capo", state_.capo);
    for (const auto& b : state_.barChoices) {
        auto* e = xml.createNewChildElement("bar");
        e->setAttribute("t", b.time);
        e->setAttribute("action", b.action);
        e->setAttribute("decided", b.decided);
        e->setAttribute("at", b.at);
        e->setAttribute("beats", b.beats);
    }
    for (const auto& r : state_.dismissed) {
        auto* e = xml.createNewChildElement("ok");
        e->setAttribute("from", r.from);
        e->setAttribute("to", r.to);
    }
    xml.setAttribute("song", state_.songFile.getFullPathName());
    xml.setAttribute("targetBpm", state_.settings.targetBpm);
    xml.setAttribute("beatsPerBar", state_.settings.beatsPerBar);
    xml.setAttribute("downbeatOffset", state_.settings.downbeatOffset);
    xml.setAttribute("float32", state_.settings.float32);
    xml.setAttribute("volume", static_cast<double>(player_.volume()));
    xml.setAttribute("metronome", player_.metronome());
    if (state_.analysis) xml.setAttribute("engine", juce::String(state_.analysis->analysis.tracking.engine));
    for (const auto& s : state_.stems) xml.createNewChildElement("stem")->setAttribute("path", s.getFullPathName());
    editsToXml(xml, state_.beatEdits, state_.clips);
    if (state_.lyrics) lyricsToXml(xml, *state_.lyrics);
    return xml.toString(juce::XmlElement::TextFormat().singleLine());
}

void Controller::restoreState(const juce::String& text) {
    const auto xml = juce::parseXML(text);
    if (!xml || !xml->hasTagName("pipoTempoIA")) return;
    player_.setVolume(static_cast<float>(xml->getDoubleAttribute("volume", 0.8)));
    player_.setMetronome(xml->getBoolAttribute("metronome"));
    const auto path = xml->getStringAttribute("song");
    Settings s;
    const double bpm = xml->getDoubleAttribute("targetBpm");
    s.targetBpm = bpm >= 40 && bpm <= 240 ? bpm : 0;
    const int perBar = xml->getIntAttribute("beatsPerBar", pipo::kAutoBeatsPerBar);
    s.beatsPerBar = perBar >= 1 && perBar <= 32 ? perBar : pipo::kAutoBeatsPerBar;
    s.downbeatOffset = juce::jlimit(-32, 32, xml->getIntAttribute("downbeatOffset"));
    s.float32 = xml->getBoolAttribute("float32");
    juce::Array<juce::File> stems;
    for (const auto* child : xml->getChildWithTagNameIterator("stem"))
        if (juce::File::isAbsolutePath(child->getStringAttribute("path")))
            stems.add(juce::File(child->getStringAttribute("path")));

    BeatEdits beats;
    std::vector<ClipOp> clips;
    editsFromXml(*xml, beats, clips);
    auto lyrics = lyricsFromXml(*xml);
    const auto restored = lyrics.empty() ? nullptr : std::make_shared<const Lyrics>(std::move(lyrics));
    // Un estado antiguo se abre como se guardo: sin completar compases.
    s.completeBars = xml->getIntAttribute("version", 1) >= 2 && xml->getBoolAttribute("completeBars", true);
    s.metre = juce::jlimit(0, 4, xml->getIntAttribute("metre"));
    // Los estados antiguos conservan su eleccion (sin cuenta o un compas).
    s.countBars = juce::jlimit(0, 2, xml->getIntAttribute("countBars", xml->getBoolAttribute("countIn") ? 1 : 0));
    s.countClicks = xml->getBoolAttribute("countClicks");
    s.respectChanges = xml->getBoolAttribute("respect");
    const int transpose = juce::jlimit(-11, 11, xml->getIntAttribute("transpose")),
              capo = juce::jlimit(0, 11, xml->getIntAttribute("capo"));
    std::vector<BarChoice> choices;
    for (const auto* child : xml->getChildWithTagNameIterator("bar")) {
        const BarChoice c{child->getDoubleAttribute("t"), juce::jlimit(0, 2, child->getIntAttribute("action")),
                          child->getBoolAttribute("decided", true), child->getDoubleAttribute("at", -1),
                          juce::jlimit(0, 32, child->getIntAttribute("beats"))};
        // La version anterior aplicaba cortes sola: de sus decisiones solo se conserva "dejar igual".
        if (xml->getIntAttribute("version", 1) >= 3 || c.action == 0) choices.push_back(c);
    }
    std::vector<SectionChoice> sections;
    for (const auto* child : xml->getChildWithTagNameIterator("section")) {
        const double bpmChosen = child->getIntAttribute("bpm");
        sections.push_back({child->getDoubleAttribute("id"), child->getBoolAttribute("metre"), child->getDoubleAttribute("from", -1),
                            child->getDoubleAttribute("to", -1), juce::jlimit(0, 2, child->getIntAttribute("mode")),
                            bpmChosen >= 40 && bpmChosen <= 240 ? static_cast<int>(bpmChosen) : 0,
                            child->getBoolAttribute("added"), child->getBoolAttribute("removed"),
                            juce::jlimit(0, 4, child->getIntAttribute("sign"))});
    }
    std::vector<Range> dismissed;
    for (const auto* child : xml->getChildWithTagNameIterator("ok"))
        dismissed.push_back({child->getDoubleAttribute("from"), child->getDoubleAttribute("to")});

    if (!juce::File::isAbsolutePath(path)) {
        const std::lock_guard lock(mutex_);
        state_.settings = s;
        changed();
        return;
    }
    const std::lock_guard lock(mutex_); // cancion y ajustes de una vez: el analisis ya los ve
    startSong(juce::File(path));
    state_.settings = s;
    state_.stems = stems; // se comprueban al procesar
    state_.beatEdits = beats;
    state_.clips = clips;
    state_.barChoices = choices;
    state_.sectionChoices = sections;
    state_.dismissed = dismissed;
    state_.lyrics = restored;
    state_.transpose = transpose;
    state_.capo = capo;
    changed();
}

// --- Hilo de trabajo ---

void Controller::run() {
    for (;;) {
        Task task;
        std::shared_ptr<std::atomic<bool>> cancel;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return quit_ || pending_; });
            if (quit_) return;
            task = std::move(*pending_);
            pending_.reset();
            running_ = task.kind;
            cancel = cancel_ = std::make_shared<std::atomic<bool>>(false);
            progress_ = 0;
        }
        pipo::Job job;
        job.cancel = cancel.get();
        job.progress = [this](double p) { progress_ = p; };
        juce::String error;
        try {
            execute(task, job);
        } catch (const pipo::Cancelled&) {
        } catch (const UserError& e) {
            error = juce::String::fromUTF8(e.what());
        } catch (const std::bad_alloc&) {
            error = tx("No hay memoria suficiente. Cierra otros programas e inténtalo de nuevo.");
        } catch (const std::exception& e) {
            error = errorText(e.what());
        }
        {
            const std::lock_guard lock(mutex_);
            running_ = JobKind::none;
            cancel_.reset();
            if (!cancel->load() && error.isNotEmpty()) state_.error = error;
            state_.busy = pending_ ? pending_->kind : JobKind::none;
            changed();
        }
        idle_.notify_all();
    }
}

void Controller::execute(const Task& task, const pipo::Job& job) {
    switch (task.kind) {
        case JobKind::load: doLoad(task.file, job); break;
        case JobKind::analyse:
        case JobKind::retrack: doAnalyse(job); break;
        case JobKind::stems: doStems(task.files, job); break;
        case JobKind::process:
        case JobKind::edit: doProcess(job); break;
        case JobKind::exporting: doExport(task.file, job); break;
        case JobKind::none: break;
    }
}

std::shared_ptr<const pipo::AudioBuffer> Controller::readAudio(const juce::File& file, const pipo::Job& job) const {
    const auto name = file.getFileName();
    const auto fail = [&](const char* text) { return UserError(tx(text) + name); };
    juce::AudioFormatManager formats;
    formats.registerFormat(new juce::WavAudioFormat(), true);
    formats.registerFormat(new juce::AiffAudioFormat(), false);
    formats.registerFormat(new juce::FlacAudioFormat(), false);
    formats.registerFormat(new juce::MP3AudioFormat(), false);
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader) throw fail("No se puede leer como audio (WAV, AIFF, MP3 o FLAC): ");
    if (reader->numChannels < 1 || reader->numChannels > 2) throw fail("Solo se admiten archivos mono o estéreo: ");
    if (!(reader->sampleRate >= 8000 && reader->sampleRate <= 384000)) throw fail("Frecuencia de muestreo no admitida: ");
    const auto length = reader->lengthInSamples;
    if (length <= 0) throw fail("El archivo no contiene audio: ");
    if (static_cast<double>(length) / reader->sampleRate > kMaxSeconds) throw fail("El archivo dura más de 20 minutos: ");

    const int channels = static_cast<int>(reader->numChannels);
    auto audio = std::make_shared<pipo::AudioBuffer>(channels, static_cast<std::size_t>(length), reader->sampleRate);
    constexpr int block = 65536;
    for (juce::int64 done = 0; done < length;) {
        job.report(static_cast<double>(done) / static_cast<double>(length));
        const int count = static_cast<int>(std::min<juce::int64>(block, length - done));
        float* pointers[2] = {};
        for (int c = 0; c < channels; ++c) pointers[c] = audio->channels[static_cast<std::size_t>(c)].data() + done;
        if (!reader->read(pointers, channels, done, count)) throw fail("El archivo está dañado o incompleto: ");
        done += count;
    }
    return audio;
}

void Controller::doLoad(const juce::File& file, const pipo::Job& job) {
    // Las tareas canceladas no publican nada: el estado ya puede ser de otra cancion.
    if (!file.existsAsFile())
        throw UserError(tx("No se encuentra el archivo: ") + file.getFileName() +
                        tx(". Puede que se haya movido; vuelve a abrirlo."));
    auto song = std::make_shared<SongData>();
    song->file = file;
    song->audio = readAudio(file, job.slice(0.0, 0.1));
    peaks(*song->audio, song->low, song->high);
    song->onsets = findOnsets(*song->audio, job.slice(0.1, 0.15), song->strength);
    {
        const std::lock_guard lock(mutex_);
        job.check();
        state_.song = song;
        publishPreview();
        changed();
    }
    try {
        doAnalyse(job.slice(0.15, 1.0));
    } catch (const pipo::Cancelled&) {
        throw;
    } catch (const std::exception&) { // sin pulso puede haber acordes
        const std::lock_guard lock(mutex_);
        if (state_.song == song) requestHarmony();
        throw;
    }
    const std::lock_guard lock(mutex_);
    job.check();
    requestHarmony();
}

// Analiza (o vuelve a decodificar, sin repetir la red) hasta que el nivel del pulso encaje con el destino.
void Controller::doAnalyse(const pipo::Job& job) {
    for (;;) {
        std::shared_ptr<const SongData> song;
        std::shared_ptr<Cache> cache;
        double reference = 0;
        {
            const std::lock_guard lock(mutex_);
            job.check();
            song = state_.song;
            cache = cache_;
            reference = state_.settings.targetBpm;
        }
        if (!song) return;
        pipo::TrackOptions options;
        if (reference > 0) options.octaveRef = reference;

        auto data = std::make_shared<AnalysisData>();
        data->referenceBpm = reference;
        juce::String notice;
        bool ai = !config_.tracker && pipo::builtWithOnnx() && config_.model.existsAsFile();
        if (!ai && !config_.tracker)
            notice = pipo::builtWithOnnx()
                         ? tx("Falta el modelo de IA: se usa el método clásico, menos fiable. Reinstala la aplicación.")
                         : tx("Versión sin IA: se usa el método clásico, menos fiable.");
        const auto runWith = [&](std::unique_ptr<pipo::BeatTracker> tracker) {
            pipo::Conformer conformer(std::move(tracker), std::make_unique<pipo::SignalsmithStretcher>());
            data->analysis = conformer.analyze(*song->audio, options, kTightness, job);
        };
        if (ai) {
            try {
                runWith(std::make_unique<pipo::AiBeatTracker>(std::make_unique<CachedModel>(*this, cache)));
            } catch (const ModelError&) { // el audio esta bien: se intenta sin la red
                ai = false;
                notice = tx("No se puede usar el modelo de IA: se usa el método clásico, menos fiable.");
            }
        }
        if (config_.tracker) {
            runWith(config_.tracker());
        } else if (!ai) {
            data->classic = true;
            runWith(std::make_unique<pipo::DpBeatTracker>());
        }

        data->accents = pipo::measureAccents(*song->audio, data->analysis.map.beatTimes(), job);
        std::vector<double> downbeats;
        for (const auto& b : data->analysis.tracking.beats)
            if (b.downbeat >= 0) downbeats.push_back(b.downbeat);
        data->metre = pipo::estimateMetre(downbeats, data->accents);
        // Sin primeros tiempos la rejilla es de 4: si la estimacion no coincide, se dice que es dudoso.
        if (const int size = data->analysis.beatsPerBar; data->classic && data->metre.beatsPerBar != size) {
            const auto other = data->metre.metre;
            pipo::applyMetre(data->metre, size == 3 ? pipo::Metre::threeFour : size == 2 ? pipo::Metre::twoFour
                                          : size == 6 ? pipo::Metre::sixEight : pipo::Metre::fourFour);
            data->metre.beatsPerBar = size;
            data->metre.alternative = other;
            data->metre.ambiguous = other != data->metre.metre;
            data->metre.confidence = std::min(data->metre.confidence, 0.5);
        }

        const std::lock_guard lock(mutex_);
        job.check();
        state_.analysis = data;
        state_.notice = notice;
        if (state_.settings.metre > 0) { // el compas elegido fija los pulsos por compas
            auto chosen = data->metre;
            pipo::applyMetre(chosen, static_cast<pipo::Metre>(state_.settings.metre));
            state_.settings.beatsPerBar = chosen.beatsPerBar;
        }
        try {
            updateBeats();
        } catch (const pipo::Error&) {
            state_.beatEdits = {};
            updateBeats();
            state_.error = tx("Las correcciones guardadas ya no encajan con este audio y se han descartado.");
        }
        updateGrid();
        publishPreview();
        changed();
        if (!needsRetrack()) return;
    }
}

namespace {
bool keptMetre(const BarEntry& e, const std::vector<SectionChoice>& sections, bool respect, int size) {
    if (e.manual || e.action != 0 || (e.issue.kind != pipo::BarIssue::Kind::shortBar && e.issue.kind != pipo::BarIssue::Kind::longBar))
        return false;
    for (const auto& c : sections)
        if (c.metre && std::abs(c.id - e.id) < 0.5) return c.mode != 0;
    return respect && e.issue.beats >= 1 && e.issue.beats != size && e.issue.beats <= 2 * size;
}

// Plan del nucleo. Con el "tiempo 1" elegido a mano se traduce a un desplazamiento; al completar
// compases, las lineas de compas se fijan para que caigan en los primeros tiempos ya corregidos.
pipo::WarpPlan makePlan(const EditedBeats& beats, const pipo::AudioBuffer& audio, const Settings& s, const BeatEdits& edits,
                        const std::vector<BarEntry>& bars, const std::vector<SectionChoice>& sections) {
    pipo::ConformOptions options;
    options.targetBpm = s.targetBpm;
    options.beatsPerBar = s.beatsPerBar > 0 ? s.beatsPerBar : juce::jlimit(1, 32, beats.analysis.beatsPerBar);
    options.downbeatOffset = s.downbeatOffset;
    if (edits.one >= 0) {
        options.downbeatOffset = 0;
        const auto base = pipo::Conformer::plan(beats.analysis, audio, options);
        const int size = base.beatsPerBar;
        int offset = static_cast<int>((beats.indexNear(edits.one) - std::llround(base.firstBeat)) % size);
        offset = (offset + size) % size;
        options.downbeatOffset = offset > size / 2 ? offset - size : offset;
        return pipo::Conformer::plan(beats.analysis, audio, options);
    }
    auto plan = pipo::Conformer::plan(beats.analysis, audio, options);
    const int size = plan.beatsPerBar;
    // Un compas distinto que se conserva corre la linea igual que completarlo.
    const auto delta = [&](const BarEntry& e) {
        if (const int d = barDelta(e, size); d != 0) return d;
        return keptMetre(e, sections, s.respectChanges, size) && size > 0 ? (size - e.issue.beats % size) % size : 0;
    };
    bool spliced = false;
    for (const auto& e : bars) spliced = spliced || delta(e) != 0;
    if (!spliced || size < 2) return plan;
    std::vector<int> votes(static_cast<std::size_t>(size), 0);
    for (int start : beats.barStarts) {
        long long position = start - std::llround(plan.firstBeat - s.downbeatOffset);
        for (const auto& e : bars)
            if (e.issue.start < start) position += delta(e);
        ++votes[static_cast<std::size_t>(((position % size) + size) % size)];
    }
    int shift = static_cast<int>(std::max_element(votes.begin(), votes.end()) - votes.begin());
    if (shift > size / 2) shift -= size;
    options.downbeatOffset = s.downbeatOffset + shift;
    return pipo::Conformer::plan(beats.analysis, audio, options);
}
} // namespace

std::vector<pipo::Chord> viewChords(const Snapshot& s, bool result) {
    std::vector<pipo::Chord> out;
    if (!s.chords) return out;
    if (!result || !s.result) return *s.chords;
    const auto& m = s.result->mapping;
    const auto base = [&](double t) { return m.toBaseSeconds(t); };
    for (const auto& c : *s.chords)
        for (const auto& [from, to] : m.timeline.ranges(base(c.start), base(c.end))) {
            auto moved = c;
            moved.start = std::max(0.0, from);
            moved.end = std::min(to, s.result->audio->duration());
            if (moved.end > moved.start) out.push_back(moved);
        }
    std::sort(out.begin(), out.end(), [](const pipo::Chord& a, const pipo::Chord& b) { return a.start < b.start; });
    return out;
}

void Controller::updateGrid() {
    if (!beatsBase_ || !state_.song) return;
    state_.beats = beatsBase_;
    const auto& a = state_.beats->analysis;
    auto settings = state_.settings;
    if (settings.targetBpm <= 0) settings.targetBpm = suggestedBpm(*state_.analysis);
    plan_.reset();
    state_.sections.clear();
    try {
        const auto p = makePlan(*state_.beats, *state_.song->audio, settings, state_.beatEdits, state_.bars, state_.sectionChoices);
        state_.grid = {p.firstBeat, p.leadBeats, p.beatsPerBar, pipo::TimeGrid::constant(settings.targetBpm, p.beatsPerBar)};
        updateSections(p, settings.targetBpm);
        applyBars(p);
        auto plan = p;
        const auto& map = state_.beats->analysis.map;
        const auto& time = state_.grid.time;
        if (!(time.singleTempo() && time.segments().size() == 1)) plan.grid = time;
        const auto& audio = *state_.song->audio;
        const double end = map.beatAt(audio.duration()) - plan.firstBeat + plan.leadBeats;
        plan.outputFrames = static_cast<std::size_t>(std::llround(time.seconds(end) * audio.sampleRate));
        plan_ = plan;
        predictShifts(plan);
        applyPulls(plan);
    } catch (const pipo::Error&) {
        state_.barLines.clear();
        state_.plainBeats = state_.beats;
        state_.pulled.clear();
        state_.shifts.clear();
        const int size = settings.beatsPerBar > 0 ? settings.beatsPerBar : a.beatsPerBar;
        state_.grid = {a.firstBeat, 0, size, pipo::TimeGrid::constant(settings.targetBpm, size)};
    }
    snapChords();
}

// Las lineas de compas de la rejilla, y encima lo que la persona corrigio por compases. Sin correcciones
// no se toca nada: el mapa y la rejilla quedan exactamente como estaban.
void Controller::applyBars(const pipo::WarpPlan& plan) {
    state_.barLines.clear();
    const auto& map = state_.beats->analysis.map;
    const auto& grid = state_.grid.time;
    const int size = std::max(1, plan.beatsPerBar);
    const int origin = static_cast<int>(std::llround(plan.firstBeat - plan.leadBeats)); // pulso en el que empieza la salida
    const double duration = state_.song->audio->duration(), end = map.beatAt(duration);
    std::vector<int> lines;
    for (long long n = 1; n < 100000; ++n) {
        lines.push_back(static_cast<int>(std::llround(grid.barStart(n))) + origin);
        if (lines.back() > end + size) break;
    }
    auto bars = makeBarState(map.beatTimes(), std::move(lines));
    bool changed = false;
    state_.lost = 0;
    for (const auto& edit : state_.beatEdits.bars) {
        if (applyBarEdit(bars, edit, size)) changed = true;
        else ++state_.lost;
    }

    if (changed) {
        auto edited = std::make_shared<EditedBeats>(*state_.beats);
        auto& a = edited->analysis;
        const auto before = state_.beats;
        const auto count = static_cast<int>(before->analysis.tracking.beats.size());
        a.tracking.beats.clear();
        edited->key.clear();
        edited->anchor.clear();
        edited->placed = bars.placed;
        for (std::size_t i = 0; i < bars.times.size(); ++i) {
            const int from = bars.source[i];
            const bool known = from >= 0 && from < count;
            auto beat = known ? before->analysis.tracking.beats[static_cast<std::size_t>(from)] : pipo::Beat{0, 0.5, 0.5, 0.0, -1};
            beat.time = bars.times[i];
            a.tracking.beats.push_back(beat);
            edited->key.push_back(known ? before->key[static_cast<std::size_t>(from)] : bars.times[i]);
            edited->anchor.push_back(known ? before->anchor[static_cast<std::size_t>(from)] : -1);
            const auto index = static_cast<double>(i);
            if (known && from == std::llround(before->analysis.firstBeat)) a.firstBeat = index;
            if (known && from == std::llround(before->analysis.lastBeat)) a.lastBeat = index;
        }
        a.map = pipo::TempoMap::fromBeatTimes(bars.times);

        pipo::TimeGrid made;
        double bpm = grid.bpm();
        for (std::size_t j = 0; j + 1 < bars.lines.size(); ++j) {
            const int beats = bars.lines[j + 1] - bars.lines[j];
            bpm = grid.bpmAt(std::max(0.0, map.beatAt(bars.timeAt(bars.lines[j])) - origin) + 0.5); // el tempo que habia ahi
            made.append({static_cast<double>(beats), bpm, beats});
        }
        made.append({static_cast<double>(size), bpm, size});
        state_.grid.time = made;
        state_.beats = edited;
    }

    for (int beat : bars.lines) {
        BarLine line;
        line.beat = beat;
        line.time = bars.timeAt(beat);
        if (line.time < -0.05 || line.time > duration) continue;
        for (const auto& e : state_.beatEdits.bars) {
            if (e.type == BarEdit::Type::move && std::abs(e.to - line.time) < 0.01) line.pinned = true;
            if (e.type == BarEdit::Type::passage && !e.lines.empty() && line.time > e.lines.front() - 0.01 &&
                line.time < e.lines.back() + 0.01)
                line.tapped = true;
        }
        state_.barLines.push_back(line);
    }
}

void Controller::predictShifts(const pipo::WarpPlan& plan) {
    state_.shifts.clear();
    const auto grid = plan.timeGrid();
    const double total = grid.beat(static_cast<double>(plan.outputFrames) / state_.song->audio->sampleRate);
    if (const double insert = countInsert(*state_.beats, plan, state_.settings.countBars); insert > 0)
        state_.shifts.push_back({-1.0e9, insert});
    for (const auto& r : rearranged(state_.bars, plan, total)) state_.shifts.push_back({r.at + r.width, static_cast<double>(r.delta)});
}

void Controller::applyPulls(const pipo::WarpPlan& plan) {
    state_.plainBeats = state_.beats;
    state_.pulled.clear();
    if (state_.beatEdits.flex.empty()) return;
    const auto& map = state_.beats->analysis.map;
    const auto& grid = state_.grid.time;
    const double offset = plan.leadBeats - plan.firstBeat;
    std::vector<Pull> pulls;
    std::vector<FlexPin> used;
    for (const auto& f : state_.beatEdits.flex) {
        double out = map.beatAt(f.line) + offset; // la linea de entonces, con los pulsos de ahora
        if (f.snapped) {
            const auto bar = grid.barAt(out);
            const double unit = std::min<double>(f.unit, bar.beats);
            out = bar.start + std::round((out - bar.start) / unit) * unit;
        }
        const Pull pull{out - offset, f.at - map.timeAt(out - offset), f.unit, f.at};
        auto next = pulls;
        next.push_back(pull);
        const bool twice = std::any_of(pulls.begin(), pulls.end(), [&](const Pull& p) { return std::abs(p.beat - pull.beat) < 0.02; });
        if (twice || !bendable(map, bendOf(next))) {
            ++state_.lost;
            continue;
        }
        pulls = std::move(next);
        used.push_back(f);
    }
    if (pulls.empty()) return;
    auto edited = std::make_shared<EditedBeats>(*state_.beats);
    edited->analysis.map = map.bent(bendOf(pulls).knots);
    for (auto& line : state_.barLines) line.time = edited->analysis.map.timeAt(map.beatAt(line.time));
    state_.beats = edited;
    state_.pulled = std::move(used);
}

// --- Numeracion ---

long long shownBar(const Snapshot& s, long long plain) {
    if (!s.plainBeats || s.grid.time.empty()) return plain;
    const double beat = s.grid.time.barStart(plain);
    return barNumberAt(s, s.plainBeats->analysis.map.timeAt(beat - s.grid.leadBeats + s.grid.firstBeat) + 1e-4);
}

long long barNumberAt(const Snapshot& s, double time) {
    if (s.result) {
        const double beat = s.result->grid.beat(s.result->mapping.toResult(time));
        return s.result->grid.barAt(beat + 1e-2).number;
    }
    if (!s.beats || s.grid.time.empty()) return 1;
    const double beat = s.beats->analysis.map.beatAt(time) - s.grid.firstBeat + s.grid.leadBeats;
    const auto bar = s.grid.time.barAt(beat + 1e-2);
    double added = 0;
    for (const auto& [at, beats] : s.shifts)
        if (beat + 1e-2 >= at) added += beats;
    return bar.number + static_cast<long long>(std::llround(added / std::max(1, bar.beats)));
}

long long plainBar(const Snapshot& s, long long shown) {
    long long plain = shown;
    for (int i = 0; i < 8; ++i) {
        const long long now = shownBar(s, plain);
        if (now == shown) break;
        plain += shown - now;
    }
    return plain;
}

std::optional<double> barSourceTime(const Snapshot& s, long long plain) {
    if (!s.beats || s.grid.time.empty()) return {};
    return s.beats->analysis.map.timeAt(s.grid.time.barStart(plain) - s.grid.leadBeats + s.grid.firstBeat);
}

int tempoOfBars(const Snapshot& s, long long from, long long to) {
    const int total = static_cast<int>(s.barTempos.size());
    const int first = static_cast<int>(juce::jlimit<long long>(0, total, from - s.firstTempoBar)),
              last = static_cast<int>(juce::jlimit<long long>(0, total, to - s.firstTempoBar));
    if (last <= first || s.settings.targetBpm <= 0) return 0;
    const auto run = pipo::measureRun(s.barTempos, first, last);
    if (!(run.natural > 0 && run.base > 0)) return 0;
    return juce::jlimit(40, 240, static_cast<int>(std::lround(run.natural / run.base * s.settings.targetBpm)));
}

juce::String positionText(const Snapshot& s, double time) {
    if (!s.beats || s.grid.time.empty() || !s.song) return {};
    time = juce::jlimit(0.0, s.song->audio->duration(), time); // el reproductor puede estar antes del principio
    pipo::TimeGrid::Bar bar;
    double beat = 0;
    long long number = 0;
    if (s.result) {
        // Antes de que empiece el resultado (lo recortado o la entrada) se dice su principio.
        beat = s.result->grid.beat(std::max(0.0, s.result->mapping.toResult(time)));
        bar = s.result->grid.barAt(beat + 0.01);
        number = bar.number;
    } else {
        beat = s.beats->analysis.map.beatAt(time) - s.grid.firstBeat + s.grid.leadBeats;
        bar = s.grid.time.barAt(beat + 0.01);
        number = barNumberAt(s, time);
    }
    const int inside = juce::jlimit(1, std::max(1, bar.beats), static_cast<int>(std::floor(beat - bar.start + 0.01)) + 1);
    return juce::String(number) + "." + juce::String(inside);
}

std::optional<double> positionTime(const Snapshot& s, const juce::String& text) {
    if (!s.beats || s.grid.time.empty()) return {};
    const auto clean = text.trim().replaceCharacter(',', '.');
    if (clean.isEmpty() || !clean.containsOnly("0123456789.")) return {};
    const long long number = clean.upToFirstOccurrenceOf(".", false, false).getLargeIntValue();
    const int beat = clean.contains(".") ? clean.fromFirstOccurrenceOf(".", false, false).getIntValue() : 1;
    if (number < 1 || number > 100000 || beat < 1 || beat > 32) return {};
    if (s.result) return s.result->mapping.toSource(s.result->grid.seconds(s.result->grid.barStart(number) + beat - 1));
    const double out = s.grid.time.barStart(plainBar(s, number)) + beat - 1;
    return s.beats->analysis.map.timeAt(out - s.grid.leadBeats + s.grid.firstBeat);
}

// --- Jalar audio ---

namespace {
// Segundos del original -> pulso del mapa y linea, para un sitio del resultado.
double mapBeatAt(const ResultData& r, double seconds) {
    const double base = r.mapping.timeline.toBase(seconds);
    const double out = r.mapping.grid.empty() ? base * r.mapping.targetBpm / 60.0 : r.mapping.grid.beat(base);
    return out - r.mapping.leadBeats + r.mapping.firstBeat;
}

// Anade un golpe jalado al conjunto (sustituye lo que hubiera en ese golpe o en esa linea).
PullOutcome addPull(std::vector<FlexPin>& list, const pipo::TempoMap& plain, double hit, double beat, double unit, bool snapped) {
    PullOutcome out;
    const double line = plain.timeAt(beat);
    const double offset = hit - line;
    const double left = line - plain.timeAt(beat - unit), right = plain.timeAt(beat + unit) - line;
    if (!(left > 0 && right > 0)) return out;
    out.stretch = std::abs(offset) / std::min(left, right);
    if (out.stretch > 0.5) {
        out.result = PullOutcome::Result::tooMuch;
        return out;
    }
    auto next = list;
    next.erase(std::remove_if(next.begin(), next.end(),
                              [&](const FlexPin& f) { return std::abs(f.at - hit) < 0.02 || std::abs(f.line - line) < 0.02; }),
               next.end());
    next.push_back({hit, line, unit, snapped});
    std::vector<Pull> pulls;
    for (const auto& f : next) {
        const double b = plain.beatAt(f.line);
        pulls.push_back({b, f.at - f.line, f.unit, f.at});
    }
    if (!bendable(plain, bendOf(pulls))) {
        out.result = PullOutcome::Result::tooMuch;
        return out;
    }
    list = std::move(next);
    out.result = PullOutcome::Result::done;
    out.count = 1;
    return out;
}
} // namespace

PullOutcome Controller::pullHit(double hit, double target, double unit, bool snapped) {
    const std::lock_guard lock(mutex_);
    if (!state_.result || !state_.plainBeats || !(unit > 0)) return {};
    const auto& r = *state_.result;
    if (std::abs(r.mapping.toResult(hit) - target) < 0.001) return {PullOutcome::Result::already, 0, 0};
    auto next = document();
    unit = std::min<double>(unit, r.grid.barAt(r.grid.beat(target) + 0.01).beats); // "compas": lo que dure ese
    const auto out = addPull(next.beats.flex, state_.plainBeats->analysis.map, hit, mapBeatAt(r, target), unit, snapped);
    if (out.result == PullOutcome::Result::done) commit(next);
    return out;
}

namespace {
// El golpe claro junto a una linea del resultado: fuerte, cerca (un quinto de pulso, 0,1 s como mucho)
// y sin otro casi igual al lado. Si ya hay un golpe fuerte en la linea, es ese.
std::optional<double> clearHit(const ResultData& r, const SongData& song, double beat) {
    const auto& onsets = song.onsets;
    const auto strengthOf = [&](double time) {
        const auto it = std::lower_bound(onsets.begin(), onsets.end(), time - 1e-6);
        return it == onsets.end() ? 0.0f : song.strength[static_cast<std::size_t>(it - onsets.begin())];
    };
    const double line = r.grid.seconds(beat);
    const double reach = std::min(kAlignMost, 0.2 * r.grid.span(beat, 1.0));
    const auto hits = strongHits(onsets, song.strength, r.mapping.toSource(line - reach), r.mapping.toSource(line + reach));
    for (double h : hits)
        if (std::abs(r.mapping.toResult(h) - line) < kAlignLeast) return h; // ya suena en su sitio
    std::optional<double> best;
    float strongest = 0, second = 0;
    double other = 0;
    for (double h : hits) {
        const float s = strengthOf(h);
        if (s > strongest) second = strongest, other = best ? *best : h, strongest = s, best = h;
        else if (s > second) second = s, other = h;
    }
    if (best && second > 0.85f * strongest && std::abs(other - *best) > 0.03) return {};
    return best;
}

// Desde que desfase se mueve algo al alinear muchos: la forma de tocar de la cancion no se cuadra.
double bulkLeast(const ResultData& r, const SongData& song) {
    std::vector<double> off;
    const double last = r.grid.beat(r.audio->duration());
    for (double b = 0; b < last; b += 1) {
        const double line = r.grid.seconds(b);
        const double reach = std::min(kAlignMost, 0.2 * r.grid.span(b, 1.0));
        double best = reach * 2;
        for (double h : strongHits(song.onsets, song.strength, r.mapping.toSource(line - reach), r.mapping.toSource(line + reach)))
            best = std::min(best, std::abs(r.mapping.toResult(h) - line));
        if (best <= reach) off.push_back(best);
    }
    if (off.empty()) return kBulkLeast;
    std::sort(off.begin(), off.end());
    return juce::jlimit(kBulkLeast, kBulkTop, off[(off.size() - 1) * 9 / 10]);
}

PullOutcome alignLine(std::vector<FlexPin>& list, const ResultData& r, const SongData& song, const pipo::TempoMap& plain, double beat,
                      double unit, double least = kAlignLeast) {
    const auto hit = clearHit(r, song, beat);
    if (!hit) return {PullOutcome::Result::noHit};
    const double off = std::abs(r.mapping.toResult(*hit) - r.grid.seconds(beat));
    if (off < least) return {PullOutcome::Result::already};
    auto out = addPull(list, plain, *hit, mapBeatAt(r, r.grid.seconds(beat)), unit, true);
    out.largestMs = 1000 * off;
    return out;
}

// Junta lo que pasa en varias lineas en una sola respuesta.
void merge(PullOutcome& total, const PullOutcome& one) {
    using R = PullOutcome::Result;
    if (one.result == R::done) {
        if (total.result != R::done) total.stretch = total.largestMs = 0;
        total.result = R::done;
        total.stretch = std::max(total.stretch, one.stretch);
        total.largestMs = std::max(total.largestMs, one.largestMs);
        ++total.count;
    } else if (total.result != R::done && one.result != R::noHit) {
        if (total.result == R::noHit || one.result != R::already) total.result = one.result, total.stretch = one.stretch;
    }
}
} // namespace

PullOutcome Controller::alignBars(double from, double to, double unit) {
    const std::lock_guard lock(mutex_);
    if (!state_.result || !state_.plainBeats || !state_.song || !(unit > 0)) return {};
    const auto& r = *state_.result;
    const auto& grid = r.grid;
    auto next = document();
    PullOutcome total{PullOutcome::Result::noHit};
    const double end = grid.beat(to) - 0.01;
    const double least = bulkLeast(r, *state_.song);
    // Todas las lineas de esa unidad: solo se tocan los golpes claramente fuera de sitio.
    for (auto bar = grid.barAt(grid.beat(from) + 0.01); bar.start < end; bar = grid.barAt(bar.start + bar.beats + 0.01)) {
        const double step = std::min<double>(unit, bar.beats);
        for (double b = bar.start; b < bar.start + bar.beats - 0.01; b += step)
            merge(total, alignLine(next.beats.flex, r, *state_.song, state_.plainBeats->analysis.map, b, step, least));
    }
    total.leastMs = 1000 * least;
    if (total.count > 0) commit(next);
    return total;
}

PullOutcome Controller::alignAt(double at, double unit) {
    const std::lock_guard lock(mutex_);
    if (!state_.result || !state_.plainBeats || !state_.song || !(unit > 0)) return {};
    const auto& r = *state_.result;
    const double beat = r.grid.beat(at);
    const auto bar = r.grid.barAt(beat + 0.01);
    const double step = std::min<double>(unit, bar.beats);
    const double line = bar.start + std::round((beat - bar.start) / step) * step;
    auto next = document();
    PullOutcome total{PullOutcome::Result::noHit};
    merge(total, alignLine(next.beats.flex, r, *state_.song, state_.plainBeats->analysis.map, line, step));
    if (total.count > 0) commit(next);
    return total;
}

bool Controller::releasePull(double hit) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    auto& list = next.beats.flex;
    const auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const FlexPin& f) { return std::abs(f.at - hit) < 0.02; }), list.end());
    return list.size() != before && commit(next);
}

// --- Correccion por compases ---

namespace {
// Un instante de lo que se ve, sin lo jalado (las correcciones por compases hablan de ese mapa).
double plainTime(const Snapshot& s, double time) {
    if (s.pulled.empty() || !s.beats || !s.plainBeats) return time;
    return s.plainBeats->analysis.map.timeAt(s.beats->analysis.map.beatAt(time));
}

BarState barState(const Snapshot& s, int& found, double line) {
    std::vector<int> lines;
    found = -1;
    for (const auto& l : s.barLines) {
        if (std::abs(plainTime(s, l.time) - line) < 0.02) found = static_cast<int>(lines.size());
        lines.push_back(l.beat);
    }
    return makeBarState(s.plainBeats ? s.plainBeats->analysis.map.beatTimes() : std::vector<double>{}, std::move(lines));
}
} // namespace

std::pair<double, double> Controller::barLimits(double line) const {
    const std::lock_guard lock(mutex_);
    int j = -1;
    const auto bars = barState(state_, j, plainTime(state_, line));
    if (j < 0 || !state_.song) return {line, line};
    auto limits = moveLimits(bars, j);
    limits.first = std::max(0.0, limits.first);
    limits.second = std::min(state_.song->audio->duration(), limits.second);
    return limits;
}

bool Controller::addBarEdit(const BarEdit& edit) {
    int j = -1;
    auto bars = barState(state_, j, edit.type == BarEdit::Type::passage ? -1.0 : edit.at);
    if (edit.type != BarEdit::Type::passage && j < 0) return false;
    if (!applyBarEdit(bars, edit, std::max(1, state_.grid.beatsPerBar))) {
        state_.error = tx("Ese cambio no encaja aquí.");
        changed();
        return false;
    }
    auto next = document();
    next.beats.bars.push_back(edit);
    return commit(next);
}

bool Controller::moveBar(double line, double time) {
    const auto [low, high] = barLimits(line);
    if (!(high > low)) return false;
    const std::lock_guard lock(mutex_);
    time = juce::jlimit(low, high, time);
    if (std::abs(time - line) < 1.0e-4) return false;
    line = plainTime(state_, line);
    auto next = document();
    for (auto& e : next.beats.bars) // volver a mover un "1" ya fijado: sigue siendo uno solo
        if (e.type == BarEdit::Type::move && std::abs(e.to - line) < 0.01) {
            e.to = time;
            return commit(next);
        }
    BarEdit edit;
    edit.type = BarEdit::Type::move;
    edit.at = line;
    edit.to = time;
    return addBarEdit(edit);
}

bool Controller::releaseBar(double line) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    // Lo jalado dentro de ese compas tambien se suelta.
    double until = line + 4;
    for (const auto& l : state_.barLines)
        if (l.time > line + 0.01) {
            until = l.time;
            break;
        }
    auto& flex = next.beats.flex;
    const auto pulls = flex.size();
    flex.erase(std::remove_if(flex.begin(), flex.end(), [&](const FlexPin& f) { return f.at > line - 0.03 && f.at < until - 0.03; }),
               flex.end());
    const bool released = flex.size() != pulls;
    line = plainTime(state_, line);
    auto& list = next.beats.bars;
    const auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const BarEdit& e) {
                                  if (e.type == BarEdit::Type::move) return std::abs(e.to - line) < 0.01;
                                  return e.type == BarEdit::Type::passage && !e.lines.empty() && line > e.lines.front() - 0.01 &&
                                         line < e.lines.back() + 0.01;
                              }),
               list.end());
    return (list.size() != before || released) && commit(next);
}

bool Controller::shiftBar(double line, int beats, bool onward) {
    if (beats == 0 || std::abs(beats) > 8) return false;
    const std::lock_guard lock(mutex_);
    BarEdit edit;
    edit.type = BarEdit::Type::shift;
    edit.at = plainTime(state_, line);
    edit.amount = beats;
    edit.onward = onward;
    return addBarEdit(edit);
}

bool Controller::recountBar(double line, int beats) {
    if (beats != 1 && beats != -1) return false;
    const std::lock_guard lock(mutex_);
    BarEdit edit;
    edit.type = BarEdit::Type::count;
    edit.at = plainTime(state_, line);
    edit.amount = beats;
    return addBarEdit(edit);
}

bool Controller::applyTaps(const std::vector<double>& lines) {
    if (lines.size() < 2) return false;
    const std::lock_guard lock(mutex_);
    BarEdit edit;
    edit.type = BarEdit::Type::passage;
    edit.at = lines.front();
    edit.lines = lines;
    return addBarEdit(edit);
}

TapFit Controller::fitTaps(const std::vector<double>& taps) const {
    const std::lock_guard lock(mutex_);
    if (!state_.song || taps.empty()) return {};
    std::vector<double> bars; // duracion de los compases cercanos, como pista
    const double middle = taps[taps.size() / 2];
    for (std::size_t i = 1; i < state_.barLines.size(); ++i)
        if (std::abs(state_.barLines[i].time - middle) < 15) bars.push_back(state_.barLines[i].time - state_.barLines[i - 1].time);
    std::sort(bars.begin(), bars.end());
    return pipoapp::fitTaps(taps, state_.song->onsets, state_.song->strength, bars.empty() ? 0 : bars[bars.size() / 2]);
}

double Controller::magnetBar(double time, double window) const {
    const std::lock_guard lock(mutex_);
    return state_.song ? magnetTime(state_.song->onsets, state_.song->strength, time, window) : time;
}

std::vector<double> Controller::strongHits(double from, double to) const {
    const std::lock_guard lock(mutex_);
    return state_.song ? pipoapp::strongHits(state_.song->onsets, state_.song->strength, from, to) : std::vector<double>{};
}

void Controller::setRespectChanges(bool respect) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.respectChanges = respect;
    for (auto& c : next.sectionChoices)
        if (!c.added && c.sign == 0) c.mode = respect ? (c.mode == 2 ? 2 : 1) : 0; // los marcadores puestos a mano se quedan
    commit(next);
}

void Controller::dismissDoubts(const std::vector<std::pair<double, double>>& ranges) {
    const std::lock_guard lock(mutex_);
    auto next = document();
    for (const auto& [from, to] : ranges) next.dismissed.push_back({from, to});
    commit(next);
}

void Controller::publishPreview() {
    if (!state_.song) return;
    auto data = std::make_shared<PreviewData>();
    data->source = state_.song->audio;
    if (state_.beats) {
        const auto& a = state_.beats->analysis;
        data->map = a.map;
        data->grid = state_.grid.time;
        data->firstBeat = state_.grid.firstBeat;
        data->leadBeats = state_.grid.leadBeats;
        const bool six = state_.metre.metre == pipo::Metre::sixEight;
        // Acento del compas; en 6/8, tambien el segundo grupo de tres o las subdivisiones.
        const auto clicks = [&](std::vector<Click>& out, double from, double to, auto time, const pipo::TimeGrid& grid,
                                double first, int countIn) {
            for (double b = from; b < to; b += 1) {
                const double beat = static_cast<double>(std::llround(b - first));
                const auto bar = grid.barAt(beat);
                const auto at = std::llround(beat - bar.start);
                const int level = at == 0 ? 2 : six && bar.beats == 6 && at == 3 ? 1 : 0;
                const bool always = countIn > 0 && beat >= 0 && beat < countIn;
                out.push_back({time(b), level, always});
                if (six && bar.beats == 2)
                    for (int k : {1, 2}) out.push_back({time(b + k / 3.0), -1, false});
            }
        };
        clicks(data->sourceClicks, std::ceil(a.map.beatAt(0)), a.map.beatAt(data->source->duration()),
               [&](double b) { return a.map.timeAt(b); }, state_.grid.time,
               static_cast<double>(std::llround(state_.grid.firstBeat)) - state_.grid.leadBeats, 0);
        if (state_.result) {
            static_cast<TimeMapping&>(*data) = state_.result->mapping;
            data->result = state_.result->audio;
            const auto& grid = state_.result->grid;
            clicks(data->resultClicks, 0, grid.beat(data->result->duration()), [&](double b) { return grid.seconds(b); }, grid, 0,
                   state_.result->countBeats);
        }
    }
    player_.setData(std::move(data));
}

void Controller::doStems(const juce::Array<juce::File>& added, const pipo::Job& job) {
    std::shared_ptr<const SongData> song;
    {
        const std::lock_guard lock(mutex_);
        song = state_.song;
    }
    if (!song) return;
    juce::Array<juce::File> good;
    juce::StringArray problems;
    for (int i = 0; i < added.size(); ++i) {
        const auto part = job.slice(static_cast<double>(i) / added.size(), static_cast<double>(i + 1) / added.size());
        const auto file = added[i];
        try {
            const auto stem = readAudio(file, part.slice(0.0, 0.3));
            const auto& mix = *song->audio;
            if (stem->sampleRate != mix.sampleRate)
                problems.add(file.getFileName() + tx(": tiene otra frecuencia de muestreo (") +
                             juce::String(stem->sampleRate / 1000.0) + " kHz; la canción, " +
                             juce::String(mix.sampleRate / 1000.0) + " kHz).");
            else if (std::abs(stem->duration() - mix.duration()) > kStemTolerance)
                problems.add(file.getFileName() + tx(": no dura lo mismo que la canción (") +
                             juce::String(stem->duration(), 2) + " s frente a " + juce::String(mix.duration(), 2) +
                             tx(" s). Expórtala desde el mismo punto de inicio y final."));
            else if (const double shift = misalignment(mix, *stem, part.slice(0.3, 1.0)); shift != 0)
                problems.add(file.getFileName() + tx(": no empieza en el mismo punto que la canción (parece ir ") +
                             juce::String(std::abs(shift), 2) + tx(shift > 0 ? " s más tarde)." : " s antes)."));
            else
                good.add(file);
        } catch (const pipo::Cancelled&) {
            throw;
        } catch (const UserError& e) {
            problems.add(juce::String::fromUTF8(e.what()));
        } catch (const pipo::Error& e) {
            problems.add(file.getFileName() + ": " + errorText(e.what()));
        }
    }
    const std::lock_guard lock(mutex_);
    job.check();
    if (!good.isEmpty()) {
        undo_.push_back(document());
        redo_.clear();
        state_.stems.addArray(good);
        state_.result.reset();
        player_.setUseResult(false);
        publishPreview();
    }
    if (!problems.isEmpty()) state_.error = tx("No se añadió: ") + problems.joinIntoString("  ");
}

void Controller::doProcess(const pipo::Job& job) {
    for (bool retrack = true; retrack;) {
        {
            const std::lock_guard lock(mutex_);
            retrack = needsRetrack();
        }
        if (retrack) doAnalyse(job.slice(0.0, 0.3));
    }
    std::shared_ptr<const SongData> song;
    std::shared_ptr<const EditedBeats> beats, pulledBeats;
    std::vector<FlexPin> pulled;
    std::shared_ptr<const Base> base;
    Settings settings;
    BeatEdits beatEdits;
    std::vector<ClipOp> clips;
    juce::Array<juce::File> stems;
    std::vector<BarEntry> bars;
    std::optional<pipo::WarpPlan> planned;
    juce::String key;
    {
        const std::lock_guard lock(mutex_);
        job.check();
        song = state_.song;
        beats = state_.plainBeats ? state_.plainBeats : state_.beats;
        pulledBeats = state_.beats;
        pulled = state_.pulled;
        settings = state_.settings;
        beatEdits = state_.beatEdits;
        clips = state_.clips;
        stems = state_.stems;
        bars = state_.bars;
        planned = plan_;
        key = timingKey();
        base = base_;
    }
    if (!song || !beats || settings.targetBpm <= 0) return;

    // 1. Estirado (lo lento). Se reutiliza si solo cambian los recortes o el formato.
    if (!planned) throw UserError(tx("El mapa de tempo resultante no es válido."));
    const auto wanted = *planned;
    if (!base || base->key != key || base->plan.firstBeat != wanted.firstBeat || base->plan.leadBeats != wanted.leadBeats ||
        base->plan.beatsPerBar != wanted.beatsPerBar || !(base->plan.grid == wanted.grid) || base->map.beatTimes() != beats->analysis.map.beatTimes()) {
        pipo::Conformer conformer; // solo warp: el analisis ya esta hecho
        auto made = std::make_shared<Base>();
        made->key = key;
        made->plan = wanted;
        made->map = beats->analysis.map;
        made->stems = stems;
        auto audio = std::make_shared<pipo::AudioBuffer>(
            conformer.render(*song->audio, beats->analysis, made->plan, job.slice(0.3, 0.55)));
        spliceAnchors(*audio, *song->audio, *beats, made->plan);
        made->audio = audio;

        // Comprobacion con el detector clasico (no vuelve a usar la red).
        try {
            pipo::TrackOptions check;
            check.hintBpm = settings.targetBpm;
            check.compare = false;
            const auto found = pipo::DpBeatTracker().track(*audio, check, job.slice(0.55, 0.65));
            const auto v = pipo::Conformer::verify(found, made->plan.timeGrid());
            if (v.beats >= 8) made->verification = v;
        } catch (const pipo::Cancelled&) {
            throw;
        } catch (const pipo::Error&) {
        }

        if (!stems.isEmpty()) {
            made->folder = claimFolder(cacheFolder_, juce::Uuid().toString());
            if (made->folder == juce::File()) throw UserError(tx("No se puede escribir en la carpeta de datos de la aplicación."));
        }
        for (int i = 0; i < stems.size(); ++i) {
            const auto part = job.slice(0.65 + 0.2 * i / stems.size(), 0.65 + 0.2 * (i + 1) / stems.size());
            const auto stem = readAudio(stems[i], part.slice(0.0, 0.2));
            if (stem->sampleRate != song->audio->sampleRate ||
                std::abs(stem->duration() - song->audio->duration()) > kStemTolerance)
                throw UserError(tx("La pista ya no coincide con la canción (duración o frecuencia): ") +
                                stems[i].getFileName());
            auto warped = conformer.render(*stem, beats->analysis, made->plan, part.slice(0.2, 1.0));
            spliceAnchors(warped, *stem, *beats, made->plan);
            const auto file = made->folder.getChildFile(juce::String(i) + ".wav");
            pipo::writeWav(toPath(file), warped, pipo::WavFormat::Float32);
            made->stemCache.add(file);
        }
        base = made;
    }

    // 2. Recortes (los mismos para todos) y archivos listos para arrastrar.
    auto result = std::make_shared<ResultData>();
    result->float32 = settings.float32;
    result->plan = base->plan;
    result->verification = base->verification;
    const double bpm = base->plan.targetBpm;
    const auto grid = base->plan.timeGrid();
    const double total = grid.beat(static_cast<double>(base->audio->frames()) / base->audio->sampleRate);
    const int size = base->plan.beatsPerBar;

    // Lo jalado: solo se rehacen esas ventanas sobre el estirado de base.
    auto warped = base->audio;
    if (!pulled.empty()) {
        auto copy = std::make_shared<pipo::AudioBuffer>(*base->audio);
        renderPulls(*copy, *song->audio, *pulledBeats, pulled, base->plan, job.slice(0.65, 0.85));
        warped = copy;
    }

    // Compases completados (sobre la rejilla, sin estirar) y compas de cuenta. Igual para todos.
    std::vector<pipo::Splice> splices;
    for (const auto& r : rearranged(bars, base->plan, total)) {
        const auto& e = *r.entry;
        const int delta = r.delta;
        const double at = r.at, width = r.width;
        if (!e.manual) {
            splices.push_back(pipo::planSplice(*warped, grid, at, e.issue.beats, size, e.action == 1));
        } else if (delta < 0) {
            splices.push_back({at, width, 0, 0});
        } else if (at - (size - delta) >= 0) { // los mismos tiempos de un compas parecido
            splices.push_back(pipo::planSplice(*warped, grid, at - (size - delta), size - delta, size, false));
        } else {
            splices.push_back({at, 0, at, static_cast<double>(delta)});
        }
    }
    std::vector<pipo::Piece> pieces;
    if (!splices.empty()) pieces = pipo::assemblePieces(total, splices);
    if (settings.countBars > 0) {
        const int count = settings.countBars * size;
        const double insert = countInsert(*beats, base->plan, settings.countBars);
        if (insert > 0) {
            if (pieces.empty()) pieces = {{0, total}};
            pieces.insert(pieces.begin(), {-insert, insert});
        }
        result->countBeats = count;
    }
    result->pieces = pieces;
    const auto joined = pieces.empty() ? grid : pipo::piecesGrid(grid, pieces);
    const auto finish = [&](const pipo::AudioBuffer& stretched) {
        auto x = pieces.empty() ? stretched : pipo::renderPieces(stretched, grid, pieces);
        return clips.empty() ? x : applyClips(x, joined, clips);
    };
    auto audio = pieces.empty() && clips.empty() ? warped : std::make_shared<const pipo::AudioBuffer>(finish(*warped));
    result->audio = audio;
    peaks(*audio, result->low, result->high);
    result->grid = grid;
    result->mapping = {pulled.empty() ? base->map : pulledBeats->analysis.map, base->plan.firstBeat, base->plan.leadBeats, bpm,
                       Timeline::build(clips, grid, base->audio->duration(), pieces, &result->grid), grid};

    // Exclusiva: otra instancia puede terminar en el mismo segundo.
    const auto folder = claimFolder(rendersFolder(), juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S"));
    if (folder == juce::File()) throw UserError(tx("No se puede escribir en la carpeta de datos de la aplicación."));
    const auto format = settings.float32 ? pipo::WavFormat::Float32 : pipo::WavFormat::Pcm24;
    try {
        const auto write = [&](const juce::File& source, const pipo::AudioBuffer& buffer) {
            job.check();
            const auto file = freshChild(folder, outputName(source, bpm));
            result->clipped += pipo::writeWav(toPath(file), buffer, format);
            result->files.add(file);
        };
        if (result->countBeats > 0 && settings.countClicks) { // los clics de la cuenta, solo en la cancion
            auto counted = *audio;
            const auto length = static_cast<std::size_t>(0.03 * counted.sampleRate);
            const auto& counting = result->grid;
            const double sr = counted.sampleRate;
            for (int k = 0; k < result->countBeats; ++k) {
                const auto from = static_cast<std::size_t>(std::llround(
                    counting.singleTempo() ? k * (sr * 60.0 / bpm) : counting.seconds(k) * sr));
                const auto bar = counting.barAt(k);
                const Click click{0, std::llround(k - bar.start) == 0 ? 2 : 0, false};
                for (auto& c : counted.channels)
                    for (std::size_t i = 0; i < length && from + i < c.size(); ++i)
                        c[from + i] += clickSample(click, static_cast<double>(i) / counted.sampleRate);
            }
            write(song->file, counted);
        } else {
            write(song->file, *audio);
        }
        for (int i = 0; i < base->stems.size(); ++i) {
            job.report(0.85 + 0.15 * i / base->stems.size());
            auto stretched = pipo::readWav(toPath(base->stemCache[i]));
            if (!pulled.empty()) renderPulls(stretched, *readAudio(base->stems[i], quiet(job)), *pulledBeats, pulled, base->plan, quiet(job));
            write(base->stems[i], pieces.empty() && clips.empty() ? stretched : finish(stretched));
            result->stemsUsed.add(base->stems[i].getFileName());
        }
        const std::lock_guard lock(mutex_);
        job.check();
        // Lo anterior que nunca salio de la app se borra.
        if (!dragged_ && lastRender_ != juce::File()) lastRender_.deleteRecursively();
        lastRender_ = folder;
        dragged_ = false;
        base_ = base;
        state_.result = result;
        updateGrid();
        publishPreview();
        if (!keepView_) player_.setUseResult(true); // tras Procesar, la vista de trabajo es el resultado
        changed();
    } catch (...) {
        folder.deleteRecursively(); // nada a medias
        throw;
    }
}

void Controller::doExport(const juce::File& destination, const pipo::Job& job) {
    std::shared_ptr<const ResultData> result;
    juce::Array<juce::File> inputs;
    {
        const std::lock_guard lock(mutex_);
        result = state_.result;
        inputs = state_.stems;
        inputs.add(state_.songFile);
    }
    if (!result) return;
    const bool single = result->files.size() == 1;
    for (int i = 0; i < result->files.size(); ++i) {
        job.report(static_cast<double>(i) / result->files.size());
        const auto target = single ? destination : freshChild(destination, result->files[i].getFileName());
        if (inputs.contains(target))
            throw UserError(tx("No se puede guardar encima de un archivo original."));
        if (!result->files[i].copyFileTo(target))
            throw UserError(tx("No se puede escribir: ") + target.getFileName() + tx(". Revisa los permisos y el espacio libre."));
    }
    // Con cambios de tempo o de compas, el mapa va al lado: el audio solo no cambia el tempo del DAW.
    const auto now = snapshot();
    if (tempoMarks(now).size() > 1) {
        const auto name = now.songFile.getFileNameWithoutExtension() + tx(" - mapa de tempo");
        const auto folder = single ? destination.getParentDirectory() : destination;
        if (!writeMidi(now, true, freshChild(folder, name + ".mid")) ||
            !freshChild(folder, name + ".txt").replaceWithText(tempoMapText(now), false, false, "\n"))
            throw UserError(tx("No se puede escribir el mapa de tempo."));
    }
}

} // namespace pipoapp
