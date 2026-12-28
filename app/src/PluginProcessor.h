#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include "Controller.h"

namespace pipoapp {

class PluginProcessor : public juce::AudioProcessor {
public:
    PluginProcessor(); // modelo y carpeta de datos por defecto
    explicit PluginProcessor(Controller::Config config);

    // Modelo incluido en el paquete y carpeta persistente del usuario.
    static Controller::Config defaultConfig();

    Controller& controller() { return controller_; }
    double hostBpm() const { return hostBpm_; } // 0 si el anfitrion no lo da
    std::function<void()> showAudioSettings;    // solo en la app independiente

    void prepareToPlay(double sampleRate, int) override { sampleRate_ = sampleRate; }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "pipoTempoIA"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "pipoTempoIA"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destination) override;
    void setStateInformation(const void* data, int size) override;

private:
    Controller controller_;
    std::atomic<double> hostBpm_{0};
    double sampleRate_ = 44100;
};

} // namespace pipoapp
