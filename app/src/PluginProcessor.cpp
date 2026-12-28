#include "PluginProcessor.h"

#include "PluginEditor.h"

namespace pipoapp {

Controller::Config PluginProcessor::defaultConfig() {
    // En Mac el modelo va en Contents/Resources; en Windows, junto al .exe o .vst3 (ruta del modulo, no del DAW).
    const auto folder = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    auto model = folder.getSiblingFile("Resources").getChildFile("beat_this.onnx");
    if (!model.existsAsFile()) model = folder.getChildFile("beat_this.onnx");
    auto data = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    data = data.getChildFile("Application Support");
#endif
    return {model, data.getChildFile("pipoTempoIA")};
}

PluginProcessor::PluginProcessor() : PluginProcessor(defaultConfig()) {}

PluginProcessor::PluginProcessor(Controller::Config config)
    : AudioProcessor(BusesProperties()
                         .withInput("Entrada", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Salida", juce::AudioChannelSet::stereo(), true)),
      controller_(std::move(config)) {}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet() &&
           (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    const juce::ScopedNoDenormals noDenormals;
    double bpm = 0;
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
            if (const auto tempo = position->getBpm()) bpm = *tempo;
    hostBpm_ = bpm;
    // Como app independiente no hay entrada que dejar pasar.
    if (wrapperType == wrapperType_Standalone) buffer.clear();
    controller_.player().process(buffer, sampleRate_);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new PluginEditor(*this); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination) {
    const auto text = controller_.saveState().toStdString();
    destination.replaceAll(text.data(), text.size());
}

void PluginProcessor::setStateInformation(const void* data, int size) {
    if (data != nullptr && size > 0 && size < 1 << 23)
        controller_.restoreState(juce::String::fromUTF8(static_cast<const char*>(data), size));
}

} // namespace pipoapp

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new pipoapp::PluginProcessor(); }
