// Pestaña "Letra" del panel, y la hoja para pegar la letra correcta.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "Controller.h"

namespace pipoapp {

enum class LyricExport { lrc, srt, txt, chords };

class LyricsPane : public juce::Component, private juce::ListBoxModel {
public:
    explicit LyricsPane(Controller& controller);

    std::function<void()> onPaste, onChooseModel;
    std::function<void(LyricExport, bool result)> onExport;

    void setData(const Snapshot& snapshot, bool result);
    void setTime(double viewTime);
    void tick(); // avance de la descarga o de la transcripcion
    void selectLine(int line);
    int selectedLine() const { return list_.getSelectedRow(); }
    void startEdit(); // edita la linea elegida
    void finishEdit(bool apply);
    void split();     // parte en el cursor de la edicion
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class List : public juce::ListBox {
    public:
        using juce::ListBox::ListBox;
        std::function<void()> onScrolled;
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
            if (onScrolled) onScrolled();
            juce::ListBox::mouseWheelMove(e, w);
        }
    };

    int getNumRows() override { return data_.lyrics ? static_cast<int>(data_.lyrics->lines.size()) : 0; }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    void selectedRowsChanged(int row) override;
    void returnKeyPressed(int) override { startEdit(); }
    void deleteKeyPressed(int) override;
    juce::String getNameForRow(int row) override;
    juce::String getTooltipForRow(int row) override;

    bool showList() const;
    void update(); // que botones se ven y con que texto
    void shift(double seconds);
    void showMore();

    Controller& controller_;
    Snapshot data_;
    bool result_ = false;
    std::vector<ViewLine> places_;
    double time_ = 0;
    int currentLine_ = -1, currentWord_ = -1, editing_ = -1;

    List list_{"Letra", nullptr};
    juce::TextEditor editor_;
    juce::Label text_, error_;
    double progress_ = 0;
    juce::ProgressBar bar_{progress_};
    juce::TextButton download_, restart_, choose_, transcribe_, remove_, cancel_;
    juce::TextButton edit_, split_, join_, delete_, earlier_, later_, here_, all_, paste_, more_;
    juce::TextButton hidden_; // lineas quitadas por repetidas
};

// Hoja sobre la ventana para pegar la letra.
class PasteSheet : public juce::Component {
public:
    PasteSheet();
    std::function<void(const juce::String&)> onAccept;
    void open();
    void setText(const juce::String& text) { editor_.setText(text); }
    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void close() { setVisible(false); }
    juce::Label title_, hint_;
    juce::TextEditor editor_;
    juce::TextButton clipboard_, cancel_, accept_;
};

} // namespace pipoapp
