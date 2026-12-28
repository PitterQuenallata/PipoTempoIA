#include "Overlays.h"

#include "Text.h"
#include "pipo/Metre.h"
#include "Theme.h"

namespace pipoapp {

namespace {
void setUp(juce::Component& parent, juce::TextButton& b, const char* text, const char* name, std::function<void()> click) {
    b.setButtonText(tx(text));
    b.setTitle(tx(name));
    b.setTooltip(tx(name));
    b.onClick = std::move(click);
    parent.addAndMakeVisible(b);
}
void card(juce::Graphics& g, juce::Rectangle<float> area) {
    const auto path = squircle(area.reduced(1), 14.0f);
    g.setColour(colour::content);
    g.fillPath(path);
    g.setColour(colour::accentLine);
    g.strokePath(path, juce::PathStrokeType(1.5f));
}
} // namespace

// --- Tarjetas que flotan ---

void Floating::moveInside(juce::Point<int> p) {
    if (auto* parent = getParentComponent())
        p = {juce::jlimit(4, juce::jmax(4, parent->getWidth() - getWidth() - 4), p.x),
             juce::jlimit(4, juce::jmax(4, parent->getHeight() - getHeight() - 4), p.y)};
    setTopLeftPosition(p);
}

void Floating::mouseDown(const juce::MouseEvent&) { from_ = getPosition(); }
void Floating::mouseDrag(const juce::MouseEvent& e) {
    // En coordenadas del padre: la tarjeta se mueve bajo el raton.
    moveInside(from_ + (e.getEventRelativeTo(getParentComponent()).getPosition() -
                        e.getEventRelativeTo(getParentComponent()).getMouseDownPosition()));
}
void Floating::mouseUp(const juce::MouseEvent& e) {
    if (e.getDistanceFromDragStart() > 2 && onMoved) onMoved();
}

SelectionStrip::SelectionStrip() {
    setTitle(tx("Compases elegidos"));
    for (auto* label : {&title_, &note_}) {
        addAndMakeVisible(label);
        label->setInterceptsMouseClicks(false, false);
        label->setMinimumHorizontalScale(0.85f);
    }
    title_.setFont(uiFont(13.5f, true));
    note_.setFont(uiFont(12.0f));
    note_.setText(tx("El audio se ajusta a este tempo; los golpes de la canción siguen siendo los mismos."),
                  juce::dontSendNotification);
    setUp(*this, listen, "▶ Escuchar", "Escuchar estos compases con el metrónomo", [this] { if (onListen) onListen(); });
    setUp(*this, align, "Alinear", "Llevar a la rejilla solo los golpes claramente fuera (hasta 100 ms); los demás se dejan",
          [this] { if (onAlign) onAlign(); });
    setUp(*this, tempo, "Cambiar tempo…", "Poner un tempo entero a estos compases", [this] { if (onTempo) onTempo(); });
    setUp(*this, section, "Hacer sección", "Convertir estos compases en una sección", [this] { if (onSection) onSection(); });
    setUp(*this, close, "✕", "Cerrar (Escape)", [this] { if (onClose) onClose(); });
    const auto accept = [this] {
        const int value = bpm.getText().getIntValue();
        if (onApplyTempo) onApplyTempo(value, metre.getSelectedId() - 1);
    };
    setUp(*this, apply, "Aplicar", "Usar este tempo", accept);
    setUp(*this, back, "Volver", "Dejarlo como estaba", [this] { stopEditing(); if (onMoved) onMoved(); });
    apply.getProperties().set("primary", true);
    bpm.setTitle(tx("Tempo de estos compases (BPM)"));
    bpm.setInputRestrictions(3, "0123456789");
    bpm.setJustification(juce::Justification::centred);
    bpm.onReturnKey = accept;
    bpm.onEscapeKey = [this] { if (onClose) onClose(); };
    addChildComponent(bpm);
    metre.setTitle(tx("Compás de este tramo"));
    metre.addItem(tx("Mismo compás"), 1);
    for (int sign = 1; sign <= 4; ++sign) metre.addItem(pipo::metreName(static_cast<pipo::Metre>(sign)), sign + 1);
    metre.setSelectedId(1, juce::dontSendNotification);
    addChildComponent(metre);
}

void SelectionStrip::show() {
    for (juce::Component* c : {static_cast<juce::Component*>(&listen), static_cast<juce::Component*>(&align),
                               static_cast<juce::Component*>(&tempo), static_cast<juce::Component*>(&section)})
        c->setVisible(!editing_);
    for (juce::Component* c : {static_cast<juce::Component*>(&bpm), static_cast<juce::Component*>(&metre),
                               static_cast<juce::Component*>(&apply), static_cast<juce::Component*>(&back),
                               static_cast<juce::Component*>(&note_)})
        c->setVisible(editing_);
    title_.setColour(juce::Label::textColourId, colour::text);
    note_.setColour(juce::Label::textColourId, colour::dim);
    bpm.setColour(juce::TextEditor::textColourId, colour::text);
    bpm.applyColourToAllText(colour::text);
    setSize(kWidth, editing_ ? kEditHeight : kHeight);
    resized();
    repaint();
}

void SelectionStrip::open(const juce::String& title, bool canAlign) {
    title_.setText(title, juce::dontSendNotification);
    align.setEnabled(canAlign);
    show();
    setVisible(true);
    toFront(false);
}

void SelectionStrip::editTempo(int value, int sign) {
    editing_ = true;
    bpm.setText(juce::String(value), false);
    metre.setSelectedId(sign + 1, juce::dontSendNotification);
    show();
}

void SelectionStrip::stopEditing() {
    editing_ = false;
    show();
}

void SelectionStrip::setListening(bool on) { listen.setButtonText(tx(on ? "■ Parar" : "▶ Escuchar")); }

void SelectionStrip::paint(juce::Graphics& g) {
    card(g, getLocalBounds().toFloat());
    if (!editing_) return;
    g.setColour(colour::dim);
    g.drawRoundedRectangle(bpm.getBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);
    g.setFont(uiFont(12.0f));
    g.drawText("BPM", bpm.getBounds().translated(bpm.getWidth() + 6, 0).withWidth(32), juce::Justification::centredLeft, false);
}

void SelectionStrip::resized() {
    auto r = getLocalBounds().reduced(10, 6);
    auto top = r.removeFromTop(22);
    close.setBounds(top.removeFromRight(26));
    title_.setBounds(top);
    r.removeFromTop(3);
    auto row = r.removeFromTop(28);
    if (!editing_) {
        const int widths[] = {92, 74, 120, 106};
        juce::Component* buttons[] = {&listen, &align, &tempo, &section};
        for (int i = 0; i < 4; ++i) {
            buttons[i]->setBounds(row.removeFromLeft(widths[i]));
            row.removeFromLeft(4);
        }
        return;
    }
    bpm.setBounds(row.removeFromLeft(64));
    row.removeFromLeft(4);
    row.removeFromLeft(38); // "BPM"
    metre.setBounds(row.removeFromLeft(128));
    row.removeFromLeft(8);
    apply.setBounds(row.removeFromLeft(84));
    row.removeFromLeft(4);
    back.setBounds(row.removeFromLeft(68));
    r.removeFromTop(5);
    note_.setBounds(r.removeFromTop(36));
}

// --- Marcar a mano ---

TapCard::TapCard() {
    setTitle(tx("Marcar el 1 a mano"));
    label_.setFont(uiFont(13.5f));
    label_.setJustificationType(juce::Justification::centred);
    label_.setMinimumHorizontalScale(1.0f);
    addAndMakeVisible(label_);
    setUp(*this, tap, "Aquí va el 1 (T)", "Pulsa en cada primer tiempo (tecla T)", [this] { if (onTap) onTap(); });
    setUp(*this, finish, "Terminar", "Ver lo que se ha marcado", [this] { if (onFinish) onFinish(); });
    setUp(*this, apply, "Aplicar", "Usar estos compases", [this] { if (onApply) onApply(); });
    setUp(*this, cancel, "Cancelar", "Dejarlo como estaba", [this] { if (onCancel) onCancel(); });
    tap.getProperties().set("primary", true);
    apply.getProperties().set("primary", true);
    tap.setTriggeredOnMouseDown(true); // al bajar el dedo, no al soltarlo
}

void TapCard::restyle() {
    label_.setColour(juce::Label::textColourId, colour::text);
    tap.setVisible(!confirming_);
    finish.setVisible(!confirming_);
    apply.setVisible(confirming_);
    resized();
    repaint();
}

void TapCard::showTapping(int taps) {
    confirming_ = false;
    label_.setText(taps == 0 ? tx("Pulsa el botón (o la tecla T) en cada «1», al compás de la canción.")
                             : tx("Marcados: ") + juce::String(taps) + tx(". Sigue hasta pasar la parte difícil."),
                   juce::dontSendNotification);
    finish.setEnabled(taps > 0);
    restyle();
}

void TapCard::showConfirm(const juce::String& text) {
    confirming_ = true;
    label_.setText(text, juce::dontSendNotification);
    restyle();
}

void TapCard::paint(juce::Graphics& g) { card(g, getLocalBounds().toFloat()); }

void TapCard::resized() {
    auto r = getLocalBounds().reduced(14, 12);
    label_.setBounds(r.removeFromTop(40));
    r.removeFromTop(6);
    auto bottom = r.removeFromBottom(30);
    r.removeFromBottom(8);
    (confirming_ ? apply : tap).setBounds(r);
    finish.setBounds(bottom.removeFromLeft(bottom.getWidth() / 2 - 3));
    cancel.setBounds(confirming_ ? getLocalBounds().reduced(14, 12).removeFromBottom(30) : bottom.withTrimmedLeft(6));
}

// --- Guia ---

Guide::Guide() {
    setTitle(tx("Cómo se usa"));
    setUp(*this, ok, "Entendido", "Cerrar la guía", [this] { if (onClose) onClose(); });
    ok.getProperties().set("primary", true);
}

juce::Rectangle<int> Guide::card() const { return getLocalBounds().withSizeKeepingCentre(520, 340); }

void Guide::paint(juce::Graphics& g) {
    g.fillAll(juce::Colours::black.withAlpha(0.45f));
    const auto area = card();
    pipoapp::card(g, area.toFloat());
    auto r = area.reduced(24, 18);
    g.setColour(colour::text);
    g.setFont(uiFont(18.0f, true));
    g.drawText(tx("Tres pasos"), r.removeFromTop(28), juce::Justification::centredLeft, false);
    r.removeFromTop(8);
    const char* const steps[] = {"Abre la canción.", "Elige el BPM y pulsa Procesar.", "Escucha y arrastra a tu DAW."};
    for (int i = 0; i < 3; ++i) {
        auto row = r.removeFromTop(38);
        const auto dot = row.removeFromLeft(28).withSizeKeepingCentre(28, 28).toFloat();
        g.setColour(colour::gold);
        g.fillEllipse(dot);
        g.setColour(colour::onGold);
        g.setFont(uiFont(15.0f, true));
        g.drawText(juce::String(i + 1), dot, juce::Justification::centred, false);
        g.setColour(colour::text);
        g.setFont(uiFont(16.0f));
        g.drawText(tx(steps[i]), row.withTrimmedLeft(12), juce::Justification::centredLeft, false);
    }
    r.removeFromTop(6);
    g.setFont(uiFont(13.0f, true));
    g.drawText(tx("Si algo se queda un poco fuera (en «Resultado»):"), r.removeFromTop(20), juce::Justification::centredLeft, false);
    g.setFont(uiFont(13.0f));
    g.setColour(colour::dim);
    for (const auto* tip : {"Arrastra un golpe hasta su línea (o botón derecho: Alinear).",
                            "Arrastra los bordes de una sección en la franja de tempo.",
                            "Arrastra por los números para elegir compases."})
        g.drawText(tx(tip), r.removeFromTop(19), juce::Justification::centredLeft, false);
}

void Guide::resized() { ok.setBounds(card().reduced(24, 18).removeFromBottom(32).removeFromRight(130)); }

void Box::paint(juce::Graphics& g) {
    if (!backed) return;
    g.setColour(colour::background.withAlpha(0.92f));
    g.fillPath(squircle(getLocalBounds().toFloat(), 10.0f));
}

// --- Divisor ---

Divider::Divider() {
    setTitle(tx("Alto de la onda"));
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    setWantsKeyboardFocus(true);
}

void Divider::paint(juce::Graphics& g) {
    g.setColour(hasKeyboardFocus(false) ? colour::focus : colour::line);
    g.fillRoundedRectangle(getLocalBounds().toFloat().withSizeKeepingCentre(60.0f, 4.0f), 2.0f);
}

bool Divider::keyPressed(const juce::KeyPress& key) {
    const bool up = key.isKeyCode(juce::KeyPress::upKey);
    if (!up && !key.isKeyCode(juce::KeyPress::downKey)) return false;
    if (onStart) onStart();
    if (onDrag) onDrag(up ? -24 : 24);
    return true;
}

} // namespace pipoapp
