// Voz a texto. La app usa whisper.cpp; las pruebas, uno de mentira.
#pragma once
#include <juce_core/juce_core.h>

#include <functional>
#include <memory>
#include <vector>

#include "Lyrics.h"
#include "pipo/AudioBuffer.h"
#include "pipo/Common.h"

namespace pipoapp {

class Transcriber {
public:
    virtual ~Transcriber() = default; // libera el modelo
    // Tiempos en segundos de `audio`. Lanza pipo::Cancelled o pipo::Error.
    virtual std::vector<HeardSegment> run(const pipo::AudioBuffer& audio, const pipo::Job& job) = 0;
};

using TranscriberFactory = std::function<std::unique_ptr<Transcriber>(const juce::File& model)>;

bool builtWithWhisper();
std::unique_ptr<Transcriber> makeWhisperTranscriber(const juce::File& model); // nullptr sin PIPO_WITH_WHISPER

} // namespace pipoapp
