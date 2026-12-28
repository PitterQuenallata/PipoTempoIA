#include "Transcriber.h"

#include "Text.h"

#ifdef PIPO_WITH_WHISPER
#include <whisper.h>

#include <algorithm>
#include <string>
#include <thread>

#include "pipo/Harmony.h"
#endif

namespace pipoapp {

#ifndef PIPO_WITH_WHISPER

bool builtWithWhisper() { return false; }
std::unique_ptr<Transcriber> makeWhisperTranscriber(const juce::File&) { return nullptr; }

#else

bool builtWithWhisper() { return true; }

namespace {

// El anfitrion no quiere ver los mensajes de la biblioteca en su consola.
void silent(ggml_log_level, const char*, void*) {}

class WhisperTranscriber : public Transcriber {
public:
    explicit WhisperTranscriber(juce::File model) : model_(std::move(model)) {}

    std::vector<HeardSegment> run(const pipo::AudioBuffer& audio, const pipo::Job& job) override {
        whisper_log_set(silent, nullptr);
        const auto pcm = pipo::resample(audio.mono(), audio.sampleRate, 16000, job.slice(0.0, 0.02));
        job.check();
        // whisper abre el archivo con una ruta en UTF-8.
        auto context = whisper_context_default_params();
        context.flash_attn = false; // los tiempos por palabra (DTW) lo necesitan apagado
        context.dtw_token_timestamps = true;
        context.dtw_aheads_preset = WHISPER_AHEADS_LARGE_V3_TURBO;
        const std::unique_ptr<whisper_context, decltype(&whisper_free)> whisper(
            whisper_init_from_file_with_params(model_.getFullPathName().toRawUTF8(), context), &whisper_free);
        if (!whisper)
            throw pipo::Error("No se puede usar la IA de letra: el modelo esta danado o falta memoria");
        job.report(0.03);

        auto params = whisper_full_default_params(WHISPER_SAMPLING_BEAM_SEARCH);
        params.beam_search.beam_size = 5;
        params.n_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u));
        params.language = "es";
        params.no_context = true; // sin arrastrar el texto anterior: menos repeticiones inventadas
        params.suppress_nst = true;
        params.token_timestamps = true;
        params.print_progress = false;
        params.print_timestamps = false;
        struct State {
            const pipo::Job& job;
        } state{job};
        params.progress_callback_user_data = &state;
        params.progress_callback = [](whisper_context*, whisper_state*, int percent, void* user) {
            const auto& j = static_cast<State*>(user)->job;
            if (j.progress) j.progress(0.03 + 0.96 * percent / 100.0);
        };
        const auto cancelled = [](void* user) {
            const auto* flag = static_cast<State*>(user)->job.cancel;
            return flag != nullptr && flag->load();
        };
        params.abort_callback_user_data = &state;
        params.abort_callback = cancelled;
        params.encoder_begin_callback_user_data = &state;
        params.encoder_begin_callback = [](whisper_context*, whisper_state*, void* user) {
            const auto* flag = static_cast<State*>(user)->job.cancel;
            return flag == nullptr || !flag->load();
        };

        const int failed = whisper_full(whisper.get(), params, pcm.data(), static_cast<int>(pcm.size()));
        job.check();
        if (failed != 0) throw pipo::Error("La IA de letra ha fallado");
        auto heard = words(whisper.get());
        // Una palabra no puede pisar a la siguiente.
        Word* previous = nullptr;
        for (auto& segment : heard)
            for (auto& word : segment.words) {
                if (previous != nullptr) {
                    word.start = std::max(word.start, previous->start);
                    previous->end = std::max(previous->start, std::min(previous->end, word.start));
                }
                previous = &word;
            }
        return heard;
    }

private:
    // Une los trozos (tokens) en palabras: un trozo que empieza por espacio abre palabra nueva.
    static std::vector<HeardSegment> words(whisper_context* w) {
        std::vector<HeardSegment> out;
        const auto eot = whisper_token_eot(w);
        for (int s = 0; s < whisper_full_n_segments(w); ++s) {
            HeardSegment segment;
            segment.noSpeech = whisper_full_get_segment_no_speech_prob(w, s);
            std::string text;
            double start = -1, end = -1;
            float sum = 0, lowest = 1;
            int count = 0;
            const auto close = [&] {
                const auto word = juce::String::fromUTF8(text.c_str()).trim();
                if (word.isNotEmpty()) segment.words.push_back({word, start, end, std::min(sum / std::max(1, count), lowest * 2)});
                text.clear();
                start = end = -1;
                sum = 0;
                lowest = 1;
                count = 0;
            };
            for (int i = 0; i < whisper_full_n_tokens(w, s); ++i) {
                const auto data = whisper_full_get_token_data(w, s, i);
                if (data.id >= eot) continue;
                const std::string piece = whisper_full_get_token_text(w, s, i);
                if (!piece.empty() && piece.front() == ' ') close();
                text += piece;
                // El instante que sale de la atencion (DTW) es estable; t0/t1 pueden irse varios segundos.
                // Cae algo despues del ataque, de ahi los margenes.
                const bool aligned = data.t_dtw >= 0;
                const double from = aligned ? static_cast<double>(data.t_dtw) / 100.0 - 0.2 : static_cast<double>(data.t0) / 100.0;
                const double to = aligned ? static_cast<double>(data.t_dtw) / 100.0 + 0.3 : static_cast<double>(data.t1) / 100.0;
                if (start < 0) start = std::max(0.0, from);
                end = std::max(end, to);
                sum += data.p;
                lowest = std::min(lowest, data.p);
                ++count;
            }
            close();
            if (!segment.words.empty()) out.push_back(std::move(segment));
        }
        return out;
    }

    juce::File model_;
};

} // namespace

std::unique_ptr<Transcriber> makeWhisperTranscriber(const juce::File& model) {
    return std::make_unique<WhisperTranscriber>(model);
}

#endif

} // namespace pipoapp
