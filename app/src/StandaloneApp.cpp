// App independiente propia: en español, sin entrada de microfono y con el estado guardado.
#include <juce_audio_utils/juce_audio_utils.h>

#include "PluginProcessor.h"
#include "Text.h"
#include "Theme.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace pipoapp {
namespace {

// Textos de JUCE que aparecen en el dialogo de audio.
const char* kSpanish = "language: Spanish\n"
                       "\"Output:\" = \"Salida:\"\n"
                       "\"Audio device type:\" = \"Tipo de dispositivo:\"\n"
                       "\"Device:\" = \"Dispositivo:\"\n"
                       "\"Sample rate:\" = \"Frecuencia de muestreo:\"\n"
                       "\"Audio buffer size:\" = \"Tamaño del búfer:\"\n"
                       "\"Active output channels:\" = \"Canales de salida:\"\n"
                       "\"Test\" = \"Probar\"\n"
                       "\"Plays a test tone\" = \"Reproduce un tono de prueba\"\n"
                       "\"Control Panel\" = \"Panel de control\"\n"
                       "\"Reset Device\" = \"Reiniciar dispositivo\"\n"
                       "\"(no audio output channels found)\" = \"(no hay canales de salida)\"\n"
                       "\"<< none >>\" = \"<< ninguno >>\"\n";

class MainWindow : public juce::DocumentWindow {
public:
    MainWindow(PluginProcessor& processor)
        : DocumentWindow("pipoTempoIA", colour::background, DocumentWindow::allButtons) {
        setUsingNativeTitleBar(true);
        setContentOwned(processor.createEditorAndMakeActive(), true);
        setResizable(true, false);
        setResizeLimits(940, 610, 2400, 1500);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }
    void closeButtonPressed() override { juce::JUCEApplicationBase::getInstance()->systemRequestedQuit(); }
};

class Application : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "pipoTempoIA"; }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String& commandLine) override {
        juce::LocalisedStrings::setCurrentMappings(
            new juce::LocalisedStrings(juce::String::fromUTF8(kSpanish), false));
        theme_ = std::make_unique<Theme>();
        juce::LookAndFeel::setDefaultLookAndFeel(theme_.get());

        processor_.reset(dynamic_cast<PluginProcessor*>(createPluginFilterOfType(juce::AudioProcessor::wrapperType_Standalone)));
        const auto folder = processor_->controller().config().dataFolder;
        folder.createDirectory();
        settingsFile_ = folder.getChildFile("app.xml");
        processor_->showAudioSettings = [this] { showAudioSettings(); };

        const auto saved = juce::parseXML(settingsFile_);
        const juce::XmlElement* audio = saved ? saved->getChildByName("DEVICESETUP") : nullptr;
        devices_.initialise(0, 2, audio, true);
        player_.setProcessor(processor_.get());
        devices_.addAudioCallback(&player_);

        if (!openFile(commandLine) && saved) processor_->controller().restoreState(saved->getStringAttribute("state"));
        window_ = std::make_unique<MainWindow>(*processor_);
    }

    void shutdown() override {
        if (processor_) {
            juce::XmlElement xml("app");
            xml.setAttribute("state", processor_->controller().saveState());
            if (auto audio = devices_.createStateXml()) xml.addChildElement(audio.release());
            xml.writeTo(settingsFile_);
        }
        devices_.removeAudioCallback(&player_);
        player_.setProcessor(nullptr);
        window_.reset();
        processor_.reset(); // cancela y espera cualquier trabajo
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        theme_.reset();
    }

    void anotherInstanceStarted(const juce::String& commandLine) override {
        openFile(commandLine);
        if (window_) window_->toFront(true);
    }

private:
    static juce::AudioProcessor* createPluginFilterOfType(juce::AudioProcessor::WrapperType type) {
        juce::AudioProcessor::setTypeOfNextNewPlugin(type);
        auto* p = createPluginFilter();
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
        return p;
    }

    bool openFile(const juce::String& commandLine) {
        const auto path = commandLine.unquoted().trim();
        if (!juce::File::isAbsolutePath(path) || !juce::File(path).existsAsFile()) return false;
        processor_->controller().loadSong(juce::File(path));
        return true;
    }

    void showAudioSettings() {
        auto selector = std::make_unique<juce::AudioDeviceSelectorComponent>(devices_, 0, 0, 2, 2, false, false, false, false);
        selector->setSize(480, 320);
        juce::DialogWindow::LaunchOptions options;
        options.content.setOwned(selector.release());
        options.dialogTitle = tx("Salida de audio");
        options.dialogBackgroundColour = colour::background;
        options.componentToCentreAround = window_.get();
        options.useNativeTitleBar = true;
        options.resizable = false;
        options.launchAsync();
    }

    std::unique_ptr<Theme> theme_;
    std::unique_ptr<PluginProcessor> processor_;
    juce::AudioDeviceManager devices_;
    juce::AudioProcessorPlayer player_;
    std::unique_ptr<MainWindow> window_;
    juce::File settingsFile_;
};

} // namespace
} // namespace pipoapp

JUCE_CREATE_APPLICATION_DEFINE(pipoapp::Application)
