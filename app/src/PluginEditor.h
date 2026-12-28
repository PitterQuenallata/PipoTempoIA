#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include "Overlays.h"
#include "Panel.h"
#include "PluginProcessor.h"
#include "Preferences.h"
#include "Theme.h"
#include "Views.h"

namespace pipoapp {

// Rectangulo que se arrastra fuera de la ventana hasta una pista del DAW.
class DragTile : public juce::Component, public juce::SettableTooltipClient {
public:
    DragTile();
    std::function<void()> onDragStarted;
    void setFiles(const juce::Array<juce::File>& files);
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent&) override { dragging_ = false; }
    void mouseDrag(const juce::MouseEvent& e) override;

private:
    juce::Array<juce::File> files_;
    bool dragging_ = false;
};

class PluginEditor : public juce::AudioProcessorEditor,
                     public juce::FileDragAndDropTarget,
                     private juce::ScrollBar::Listener,
                     private juce::Timer {
public:
    explicit PluginEditor(PluginProcessor& processor);
    ~PluginEditor() override;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray&, int, int) override;
    void fileDragExit(const juce::StringArray&) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    void refresh(); // pone los controles al dia con el controlador (lo usa tambien el temporizador)
    WaveformView& waveform() { return waveform_; }
    void showRange(double start, double length);
    void setViewResult(bool result);
    void setGridKind(GridKind kind);
    void setTheme(ThemeChoice choice); // preferencia de la persona, comun a todas las instancias
    BottomPanel& panel() { return panel_; }
    PasteSheet& pasteSheet() { return paste_; }

    // "Escuchar": de dos compases antes a dos despues, con metronomo. Otra vez, para.
    void listen(const juce::String& key, double from, double to); // segundos del original
    void stopListening();
    bool listening() const { return listen_.on; }
    std::pair<double, double> listeningRange() const { return {listen_.start, listen_.end}; }
    void tickListening(); // para al llegar al final (lo llama el temporizador)
    // Tras un cambio que deja viejo el resultado, se vuelve a procesar tras una pausa corta.
    bool autoUpdate(std::uint32_t now);
    bool outdated() const { return outdated_; }
    static constexpr std::uint32_t kUpdatePause = 1500;

    // Compases elegidos (tira flotante), menus contextuales y "Marcar el 1 a mano".
    SelectionStrip& barStrip() { return barStrip_; }
    void runMenu(MenuAct act, const WaveformView::Target& target);
    void alignSelection();
    void editSelectionTempo();
    void applySelectionTempo(int bpm, int sign);
    void addMarkerAt(long long bar); // "+ Marcador" y doble clic en la linea de tempo (sin contar la entrada)
    void pull(double hit, double view, bool snapped);
    void goTo(const juce::String& position); // "87.3"
    juce::Label& positionField() { return position_; }
    juce::ComboBox& unitBox() { return pullUnit_; }
    juce::String hintText() const { return hint_; }
    void startTapping(double from); // segundos del original
    void tap();
    void tapAt(double sourceTime);
    void finishTapping();
    void applyTapping();
    void cancelTapping();
    bool tapping() const { return tapping_; }
    TapCard& tapCard() { return taps_; }

    void showGuide(bool show);
    bool guideVisible() const { return guide_.isVisible(); }

private:
    void timerCallback() override;
    void showContext(juce::Point<float> at);
    void updateBarStrip();
    void placeFloating(Floating& card, const char* key, juce::Point<int> fallback);
    void remember(const Floating& card, const char* key);
    juce::Point<int> stripPlace() const;
    void report(const PullOutcome& outcome, bool selection);
    std::optional<double> selectedSection() const;
    double pullBeats() const;
    void scrollBarMoved(juce::ScrollBar*, double start) override;
    void axisChanged();
    void zoomTo(double factor, double around);
    void updateContext(); // barra de acciones segun la vista y la seleccion
    void updateProjectButton();
    void commitBpm();
    void setBpm(double bpm);
    void clip(ClipOp::Type type, double gainDb = 0);
    void applyTheme();
    void showThemeMenu();
    void showMenu();
    void layoutStrip();
    void layoutAdvanced();
    int advancedHeight(int width) const;
    void layoutInspector(juce::Rectangle<int> r);
    void hint(const juce::String& text); // aviso que dura unos segundos en la linea de estado
    void undo(bool redo);
    void exportText(bool midi);
    void exportLyrics(LyricExport format, bool result);
    void chooseModel();
    void chooseSong();
    void chooseStems();
    void chooseExport();
    void chooseMap();
    void togglePlay();
    void say(const juce::String& text, juce::Colour tint);

    PluginProcessor& processor_;
    Controller& controller_;
    Theme theme_;
    juce::TooltipWindow tooltips_{this, 600};
    Preferences preferences_;
    int themeShown_ = -1; // 0 claro, 1 oscuro
    int ticks_ = 0;

    TimeAxis axis_;
    WaveformView waveform_{axis_};
    TempoView tempo_{axis_};
    ChordLane lane_{axis_};
    LyricLane words_{axis_};
    BottomPanel panel_;
    PasteSheet paste_;
    juce::TextButton menu_, help_, extendHere_, cutHere_;
    Box strip_, advanced_; // fondo de los botones que flotan, y ajustes avanzados
    Divider divider_;
    SelectionStrip barStrip_;
    TapCard taps_;
    Guide guide_;
    juce::Label unit_;
    juce::ScrollBar scroll_{false};

    // Barra superior
    juce::TextButton open_, viewOriginal_, viewResult_, undo_, redo_, restore_;
    juce::Label songName_, songInfo_;
    // Acciones sobre marcadores o seleccion
    juce::TextButton one_, deleteMarker_, resetMarker_, resetAll_;
    juce::TextButton trim_, cut_, silence_, quieter_, louder_, fadeIn_, fadeOut_;
    // Transporte
    juce::TextButton rewind_, play_, metronome_, magnet_, zoomOut_, zoomIn_, zoomAll_, cancel_;
    juce::TextButton beats_, lower_, taller_; // "Ver pulsos" y alto de la onda
    juce::TextButton marker_, tapHere_;
    juce::ComboBox pullUnit_;
    juce::Label position_;
    juce::Slider volume_;
    juce::ComboBox grid_;
    GridKind gridKind_ = GridKind::quarter; // la elegida (preferencia de la persona)
    juce::Label message_;
    double progress_ = 0;
    juce::ProgressBar progressBar_{progress_};
    // Inspector
    juce::Label bpmLabel_, detected_, barLabel_, oneLabel_, stemsInfo_;
    juce::TextEditor bpm_;
    juce::TextButton half_, twice_, suggested_, project_, downEarlier_, downLater_;
    juce::ComboBox bar_, format_, countIn_;
    juce::TextButton fixed_, respect_, complete_, countClicks_, curve_;
    juce::Label mode_, metreInfo_;
    juce::TextButton acceptAll_;
    juce::TextButton process_, addStems_, clearStems_, save_;
    DragTile drag_;
    juce::Label map_;          // tempo por compases, si el resultado cambia de tempo
    juce::TextButton saveMap_;

    std::unique_ptr<juce::FileChooser> chooser_;
    juce::Image backdrop_; // fondo y cristal en cache
    std::uint64_t revision_ = 0;
    bool modelSeen_ = false; // otra instancia puede descargar o borrar la IA
    Snapshot state_;
    bool viewResult_shown_ = false, dropHover_ = false;
    juce::Rectangle<int> topPanel_, inspectorPanel_, transportPanel_, stemsArea_;
    struct Listening {
        bool on = false, metronome = false;
        juce::String key;
        double start = 0, end = 0;
    } listen_;
    bool hadResult_ = false, outdated_ = false;
    std::uint32_t changedAt_ = 0;
    juce::String timingSeen_;
    const SongData* openedFor_ = nullptr; // cancion para la que ya se abrio "Revisar"
    int lostSeen_ = 0;
    bool tapping_ = false, tapMetronome_ = false;
    std::vector<double> tapped_;
    TapFit fit_;
    juce::String hint_;
    int hintTicks_ = 0, dividerFrom_ = 0;
    double zoomTargetStart_ = 0, zoomTargetLength_ = 0;
    std::uint32_t lastBlocks_ = 0;
    int stalled_ = 0;
};

} // namespace pipoapp
