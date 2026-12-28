// Panel inferior plegable: "Revisar", acordes y letra.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "Controller.h"
#include "LyricsPanel.h"
#include "Naming.h"
#include "Preferences.h"
#include "Review.h"

namespace pipoapp {

enum class PanelTab { review = 0, chords = 1, lyrics = 2 };

// Tramo que conviene revisar, ya unido con sus vecinos.
struct Doubt {
    double from = 0, to = 0; // segundos del original
    bool bar = false;        // es un compas raro, no el pulso
    bool count = false;      // no se sabe cuantos compases hay
};
std::vector<Doubt> visibleDoubts(const Snapshot& snapshot);

// Una fila de "Revisar": hora, una frase, Escuchar, un boton para cambiarlo y "Mas".
class ReviewRow : public juce::Component {
public:
    ReviewRow(const ReviewItem& item, std::function<void(const ReviewAction&)> run, std::function<void()> listen,
              std::function<void()> expand);
    const ReviewItem& item() const { return item_; }
    void setTimes(const juce::String& clock);
    void setListening(bool on);
    void setExpanded(bool on);
    bool expanded() const { return expanded_; }
    int heightFor(int width) const;
    void resized() override;
    void paint(juce::Graphics& g) override;
    juce::TextButton& listenButton() { return listen_; }
    juce::TextButton& primaryButton() { return primary_; }
    juce::TextButton& moreButton() { return more_; }
    juce::String text() const { return title_.getText(); }

private:
    int primaryWidth() const;
    int moreRows(int width, bool place);
    ReviewItem item_;
    juce::Label title_, detail_;
    juce::TextButton listen_, primary_, more_;
    std::vector<std::unique_ptr<juce::TextButton>> extra_;
    bool expanded_ = false;
};

class ReviewPane : public juce::Component {
public:
    explicit ReviewPane(Controller& controller);
    void setData(const Snapshot& snapshot);
    // Los ajustes avanzados (los pone el editor) van plegados al final de la lista.
    void setAdvanced(juce::Component& box, std::function<int(int)> height);
    void setAdvancedOpen(bool open);
    bool advancedOpen() const { return advancedOpen_; }
    void setListening(const juce::String& key);
    void run(const ReviewItem& item, const ReviewAction& action);

    std::function<void(const juce::String&, double, double)> onListen; // (clave, desde, hasta) del original
    std::function<void(double, double)> onTap;                          // marcar a mano ahi
    std::function<void(bool)> onView;                                   // pasar al resultado o al original

    const std::vector<ReviewItem>& items() const { return items_; }
    juce::String summary() const { return summary_.getText(); }
    std::vector<ReviewRow*> rows();
    int contentHeight() const; // lo que necesita para verse entero
    void expand(const juce::String& key);
    void resized() override;

    // Casillas para escribir: a que compas llevar un arreglo, el tempo de un tramo o sus compases.
    enum class Edit { none, bpm, add, limits, move };
    void startEdit(Edit kind, double id);
    void finishEdit(bool apply);
    Edit editing() const { return editing_; }
    std::function<std::optional<std::pair<long long, long long>>()> selectedBars;
    std::function<long long()> barOffset;

private:
    long long offset() const { return barOffset ? barOffset() : 0; }
    void layoutList();

    Controller& controller_;
    Snapshot data_;
    std::vector<ReviewItem> items_;
    juce::Label summary_;
    juce::TextButton advancedButton_;
    juce::Viewport view_;
    juce::Component content_;
    std::vector<std::unique_ptr<ReviewRow>> rows_, old_;
    juce::Component* advanced_ = nullptr;
    std::function<int(int)> advancedHeight_;
    bool advancedOpen_ = false;
    juce::String signature_, listening_;
    juce::Label editLabel_;
    juce::TextEditor editText_;
    juce::TextButton editOk_, editCancel_;
    Edit editing_ = Edit::none;
    double editId_ = 0;
};

class ChordsPane : public juce::Component {
public:
    ChordsPane(Controller& controller, Preferences& preferences);
    void setData(const Snapshot& snapshot, bool result);
    void setTime(double viewTime);
    void paint(juce::Graphics& g) override;
    void resized() override;
    std::function<void()> onNamingChanged, onExportMidi, onExportSheet;

private:
    std::vector<pipo::Chord> list() const;
    std::pair<int, int> current() const; // indice del acorde actual y del siguiente, o -1
    void paintGuitar(juce::Graphics& g, juce::Rectangle<float> area, const pipo::Chord* chord, const std::vector<int>& lit,
                     const Naming& names) const;
    void paintPiano(juce::Graphics& g, juce::Rectangle<float> area, const std::vector<int>& lit, const Naming& names) const;
    Naming naming() const;
    int shift() const { return data_.transpose - data_.capo; } // lo que se digita

    Controller& controller_;
    Preferences& preferences_;
    Snapshot data_;
    bool result_ = false;
    std::vector<pipo::Chord> chords_;
    double time_ = 0;
    int shownIndex_ = -2;
    std::vector<int> shownNotes_;
    juce::TextButton names_, simple_, mode_, transposeDown_, transposeUp_, capoDown_, capoUp_, midi_, sheet_;
};

class BottomPanel : public juce::Component {
public:
    static constexpr int kTabs = 28;
    BottomPanel(Controller& controller, Preferences& preferences);
    ReviewPane& review() { return review_; }
    ChordsPane& chords() { return chords_; }
    LyricsPane& lyrics() { return lyrics_; }
    void tick(); // avance de los trabajos de letra

    std::function<void()> onLayoutChanged;

    void setData(const Snapshot& snapshot, bool result);
    bool isOpen() const { return preferences_.get("panelAbierto", 0) != 0; }
    PanelTab tab() const { return static_cast<PanelTab>(juce::jlimit(0, 2, preferences_.get("vista", 0))); }
    void show(PanelTab tab);
    void setOpen(bool open);
    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    void updateTabs();

    Controller& controller_;
    Preferences& preferences_;
    juce::TextButton reviewTab_, chordsTab_, lyricsTab_, fold_;
    ReviewPane review_;
    ChordsPane chords_;
    LyricsPane lyrics_;
};

} // namespace pipoapp
