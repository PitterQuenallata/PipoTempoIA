// Parte de Controller: la letra. Descarga del modelo, transcripcion (un hilo aparte) y ediciones.
#include <algorithm>
#include <chrono>

#include "Controller.h"
#include "Text.h"

namespace pipoapp {
namespace {

// Una transcripcion (cerca de 1 GB) y una descarga a la vez en todo el programa, haya las instancias que haya.
std::timed_mutex& transcriptionMutex() {
    static std::timed_mutex m;
    return m;
}
std::timed_mutex& downloadMutex() {
    static std::timed_mutex m;
    return m;
}

std::unique_lock<std::timed_mutex> waitFor(std::timed_mutex& mutex, const pipo::Job& job) {
    std::unique_lock lock(mutex, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(50))) job.check();
    return lock;
}

} // namespace

std::vector<ViewLine> viewLyrics(const Snapshot& s, bool result) {
    std::vector<ViewLine> out;
    if (!s.lyrics || !s.song) return out;
    const auto& lyrics = *s.lyrics;
    const bool mapped = result && s.result;
    // Tramos de la vista en los que suena [from, to) del original.
    const auto ranges = [&](double from, double to) {
        if (!mapped) return std::vector<std::pair<double, double>>{{from, to}};
        const auto& m = s.result->mapping;
        const auto base = [&](double t) { return m.toBaseSeconds(t); };
        auto all = m.timeline.ranges(base(from), base(to));
        std::sort(all.begin(), all.end());
        const double duration = s.result->audio->duration();
        std::vector<std::pair<double, double>> merged;
        for (auto [a, b] : all) {
            a = std::max(0.0, a);
            b = std::min(b, duration);
            if (b <= a) continue;
            if (!merged.empty() && a - merged.back().second < 0.05) merged.back().second = std::max(merged.back().second, b);
            else merged.push_back({a, b});
        }
        return merged;
    };
    for (int i = 0; i < static_cast<int>(lyrics.lines.size()); ++i) {
        const auto& line = lyrics.lines[static_cast<std::size_t>(i)];
        if (!line.timed()) continue;
        std::vector<ViewLine> places;
        for (const auto& [a, b] : ranges(line.start, lineEnd(lyrics, i))) places.push_back({i, a, b, {}});
        bool anyWord = false;
        for (int w = 0; w < static_cast<int>(line.words.size()); ++w) {
            const auto& word = line.words[static_cast<std::size_t>(w)];
            if (!word.timed()) continue;
            anyWord = true;
            for (const auto& [a, b] : ranges(word.start, std::max(word.end, word.start + 0.05))) {
                const double middle = (a + b) / 2;
                for (auto& p : places)
                    if (middle >= p.start - 0.05 && middle <= p.end + 0.05) {
                        p.words.push_back({w, a, b});
                        break;
                    }
            }
        }
        for (auto& p : places)
            if (!p.words.empty() || !anyWord || p.end - p.start > 0.5) out.push_back(std::move(p));
    }
    std::stable_sort(out.begin(), out.end(), [](const ViewLine& a, const ViewLine& b) { return a.start < b.start; });
    return out;
}

int viewLineAt(const std::vector<ViewLine>& lines, double time) {
    int found = -1;
    for (std::size_t i = 0; i < lines.size() && lines[i].start <= time + 1e-6; ++i)
        if (time < lines[i].end) found = static_cast<int>(i);
    return found;
}

// --- Trabajos ---

void Controller::stopLyrics() {
    lyricsPending_.reset();
    if (lyricsCancel_) lyricsCancel_->store(true);
    connection_.cancel();
    if (!lyricsRunning_) state_.lyricsJob = LyricsJob::none;
}

void Controller::postLyrics(LyricsJob kind, juce::File file, bool restart) {
    if (state_.lyricsJob != LyricsJob::none) return; // uno cada vez; primero se cancela
    state_.lyricsError.clear();
    state_.lyricsNotice.clear();
    state_.lyricsJob = kind;
    lyricsProgress_ = 0;
    lyricsPending_ = LyricsTask{kind, std::move(file), restart, state_.song};
    lyricsWake_.notify_all();
    changed();
}

void Controller::downloadLyricsModel(bool restart) {
    const std::lock_guard lock(mutex_);
    postLyrics(LyricsJob::downloading, {}, restart);
}

void Controller::useLyricsModelFile(const juce::File& file) {
    const std::lock_guard lock(mutex_);
    postLyrics(LyricsJob::installing, file, false);
}

void Controller::removeLyricsModel() {
    const std::lock_guard lock(mutex_);
    if (state_.lyricsJob != LyricsJob::none) return;
    std::unique_lock busy(transcriptionMutex(), std::try_to_lock);
    if (!busy || !models_.remove())
        state_.lyricsError = tx("Ahora no se puede borrar: otra ventana la está usando.");
    changed();
}

void Controller::transcribe() {
    const std::lock_guard lock(mutex_);
    if (!state_.song) return;
    if (!models_.ready()) {
        state_.lyricsError = tx("Primero hay que descargar la IA de letra.");
        changed();
        return;
    }
    postLyrics(LyricsJob::transcribing, {}, false);
}

void Controller::cancelLyrics() {
    const std::lock_guard lock(mutex_);
    stopLyrics();
    idle_.notify_all();
    changed();
}

void Controller::runLyrics() {
    for (;;) {
        LyricsTask task;
        std::shared_ptr<std::atomic<bool>> cancel;
        {
            std::unique_lock lock(mutex_);
            lyricsWake_.wait(lock, [this] { return quit_ || lyricsPending_; });
            if (quit_) return;
            task = std::move(*lyricsPending_);
            lyricsPending_.reset();
            cancel = lyricsCancel_ = std::make_shared<std::atomic<bool>>(false);
            lyricsRunning_ = true;
        }
        pipo::Job job;
        job.cancel = cancel.get();
        job.progress = [this](double p) { lyricsProgress_ = p; };
        const auto stage = [&](LyricsJob kind) {
            const std::lock_guard lock(mutex_);
            job.check();
            if (state_.lyricsJob == kind) return;
            state_.lyricsJob = kind;
            changed();
        };
        juce::String error, notice;
        std::shared_ptr<const Lyrics> made;
        try {
            if (task.kind == LyricsJob::downloading || task.kind == LyricsJob::installing) {
                stage(LyricsJob::waiting); // puede que otra ventana lo este descargando
                const auto here = waitFor(downloadMutex(), job);
                juce::InterProcessLock programs("pipoTempoIA-modelo-" + models_.spec().sha256.substring(0, 12));
                while (!programs.enter(100)) job.check();
                stage(task.kind);
                if (task.kind == LyricsJob::downloading) models_.download(task.restart, job, connection_);
                else models_.install(task.file, job);
                notice = tx("La IA de letra está lista.");
            } else if (task.song) {
                stage(LyricsJob::waiting);
                const auto here = waitFor(transcriptionMutex(), job);
                stage(LyricsJob::transcribing);
                std::vector<HeardSegment> heard;
                {
                    auto transcriber = config_.transcriber ? config_.transcriber(models_.file())
                                                           : makeWhisperTranscriber(models_.file());
                    if (!transcriber) throw ModelStoreError(tx("Esta versión no incluye la IA de letra."));
                    heard = transcriber->run(*task.song->audio, job);
                } // el modelo se libera aqui
                job.check();
                std::vector<HeardSegment> repeated;
                heard = cleanSegments(std::move(heard), task.song->audio->mono(), task.song->audio->sampleRate, &repeated);
                auto lyrics = linesFrom(heard);
                lyrics.hidden = hiddenLines(repeated);
                if (lyrics.lines.empty()) error = tx("No se oyó ninguna letra en esta canción.");
                else made = std::make_shared<const Lyrics>(std::move(lyrics));
            }
        } catch (const pipo::Cancelled&) {
        } catch (const ModelStoreError& e) {
            error = juce::String::fromUTF8(e.what());
        } catch (const std::bad_alloc&) {
            error = tx("No hay memoria suficiente. Cierra otros programas e inténtalo de nuevo.");
        } catch (const std::exception& e) {
            error = juce::String(e.what()).startsWith("No se puede usar")
                        ? tx("No se puede usar la IA de letra: falta memoria o el archivo está dañado. "
                             "Quítala y vuelve a descargarla.")
                        : tx("No se pudo sacar la letra: ") + errorText(e.what());
        }
        {
            const std::lock_guard lock(mutex_);
            lyricsRunning_ = false;
            if (!cancel->load()) {
                if (made && state_.song == task.song) {
                    auto next = document();
                    next.lyrics = made;
                    commit(next); // se puede deshacer: la letra anterior no se pierde
                    notice = tx("Letra lista. Repásala: la IA se equivoca, sobre todo al cantar.");
                }
                state_.lyricsError = error;
                state_.lyricsNotice = notice;
            }
            state_.lyricsJob = lyricsPending_ ? lyricsPending_->kind : LyricsJob::none;
            changed();
        }
        idle_.notify_all();
    }
}

// --- Ediciones ---

template <typename Change> bool Controller::changeLyrics(Change&& change) {
    const std::lock_guard lock(mutex_);
    if (!state_.lyrics) return false;
    Lyrics copy = *state_.lyrics;
    if (!change(copy) || copy == *state_.lyrics) return false;
    auto next = document();
    next.lyrics = copy.empty() ? nullptr : std::make_shared<const Lyrics>(std::move(copy));
    state_.lyricsNotice.clear();
    return commit(next);
}

bool Controller::pasteLyrics(const juce::String& text) {
    const std::lock_guard lock(mutex_);
    if (!state_.lyrics || state_.lyrics->heard.empty()) return false;
    auto made = alignLyrics(text.substring(0, 60000), state_.lyrics->heard);
    if (made.lines.empty()) return false;
    const int missing = untimedLines(made), total = static_cast<int>(made.lines.size());
    auto next = document();
    next.lyrics = std::make_shared<const Lyrics>(std::move(made));
    state_.lyricsError.clear();
    state_.lyricsNotice = missing == 0
                              ? tx("Letra colocada. Comprueba los tiempos al escuchar.")
                              : juce::String(missing) + " de " + juce::String(total) +
                                    tx(" líneas quedaron sin tiempo: ponlas a mano con «Aquí».");
    return commit(next);
}

bool Controller::editLyricLine(int line, const juce::String& text) {
    return changeLyrics([&](Lyrics& l) { return setLineText(l, line, text); });
}
bool Controller::splitLyricLine(int line, int first) {
    return changeLyrics([&](Lyrics& l) { return splitLine(l, line, first); });
}
bool Controller::joinLyricLine(int line) {
    return changeLyrics([&](Lyrics& l) { return joinWithNext(l, line); });
}
bool Controller::deleteLyricLine(int line) {
    return changeLyrics([&](Lyrics& l) { return removeLine(l, line); });
}
bool Controller::shiftLyrics(int line, double seconds) {
    return changeLyrics([&](Lyrics& l) { return shiftLines(l, line, seconds); });
}
bool Controller::setLyricLineStart(int line, double time) {
    return changeLyrics([&](Lyrics& l) { return setLineStart(l, line, time); });
}

void Controller::restoreRemovedLyrics() {
    changeLyrics([](Lyrics& l) { return restoreHidden(l); });
}

void Controller::clearLyrics() {
    const std::lock_guard lock(mutex_);
    auto next = document();
    next.lyrics = nullptr;
    state_.lyricsNotice.clear();
    commit(next);
}

} // namespace pipoapp
