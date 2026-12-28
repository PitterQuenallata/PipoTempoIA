// Lo que flota sobre la ventana: la tira de los compases elegidos, la tarjeta para marcar el 1 a mano,
// la guia de tres pasos, el divisor del panel y la caja de ajustes avanzados.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace pipoapp {

// Tarjeta que se puede llevar a otro sitio arrastrandola; no se sale de la ventana.
class Floating : public juce::Component {
public:
    std::function<void()> onMoved;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void moveInside(juce::Point<int> topLeft); // ahi, sin salirse

private:
    juce::Point<int> from_;
};

// Lo que se puede hacer con los compases elegidos: cuatro botones, o el tempo de ese tramo.
class SelectionStrip : public Floating {
public:
    SelectionStrip();
    std::function<void()> onListen, onAlign, onTempo, onSection, onClose;
    std::function<void(int, int)> onApplyTempo; // (BPM, compas: pipo::Metre o 0)
    void open(const juce::String& title, bool canAlign);
    void editTempo(int bpm, int sign);
    void stopEditing();
    bool editing() const { return editing_; }
    void setListening(bool on);
    juce::String title() const { return title_.getText(); }
    void paint(juce::Graphics& g) override;
    void resized() override;

    static constexpr int kWidth = 424, kHeight = 66, kEditHeight = 116;
    juce::TextButton listen, align, tempo, section, close, apply, back;
    juce::TextEditor bpm;
    juce::ComboBox metre;

private:
    juce::Label title_, note_;
    bool editing_ = false;
    void show();
};

class TapCard : public Floating {
public:
    TapCard();
    void showTapping(int taps);
    void showConfirm(const juce::String& text);
    bool confirming() const { return confirming_; }
    juce::String text() const { return label_.getText(); }
    static constexpr int kWidth = 380, kHeight = 158;
    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void()> onTap, onFinish, onApply, onCancel;
    juce::TextButton tap, finish, apply, cancel;

private:
    void restyle();
    juce::Label label_;
    bool confirming_ = false;
};

class Guide : public juce::Component {
public:
    Guide();
    void paint(juce::Graphics& g) override;
    void resized() override;
    std::function<void()> onClose;
    juce::TextButton ok;

private:
    juce::Rectangle<int> card() const;
};

// Raya que se arrastra para repartir la altura entre la onda y el panel.
class Divider : public juce::Component {
public:
    Divider();
    std::function<void()> onStart;
    std::function<void(int)> onDrag; // pixeles desde que se agarro
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent&) override { if (onStart) onStart(); }
    void mouseDrag(const juce::MouseEvent& e) override { if (onDrag) onDrag(e.getDistanceFromDragStartY()); }
    bool keyPressed(const juce::KeyPress& key) override;
};

struct Box : juce::Component {
    bool backed = false; // con fondo, para lo que flota sobre la onda
    std::function<void()> onResized;
    void paint(juce::Graphics& g) override;
    void resized() override { if (onResized) onResized(); }
};

} // namespace pipoapp
