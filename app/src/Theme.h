// Aspecto claro u oscuro en grises neutros, paneles de cristal solo en los controles y oro para la accion principal,
// el cursor, la seleccion y el tiempo 1. Inspirado en el lenguaje Liquid Glass de Apple.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace pipoapp {

// Colores del tema activo. Se leen al dibujar: nadie debe guardarlos al construirse.
namespace colour {
inline juce::Colour background, content, panel, line, text, dim, faint, gold, goldBright, goldPressed, onGold, wave,
    marker, doubt, doubtText, error, ink, accentText, accentLine, focus;
inline bool dark = true;

inline void use(bool darkTheme) {
    const auto c = [darkTheme](juce::uint32 d, juce::uint32 l) { return juce::Colour(darkTheme ? d : l); };
    dark = darkTheme;
    background = c(0xff111113, 0xffe9e9ec);
    content = c(0xff09090a, 0xffffffff);
    panel = c(0xff1e1e21, 0xfffafafb);
    line = c(0xff46464c, 0xffbdbdc4);
    text = c(0xfff4f4f5, 0xff141416);
    dim = c(0xffb9b9bf, 0xff47474d);
    faint = c(0xff7d7d84, 0xff8b8b92);
    gold = c(0xffd9b25f, 0xffe3b23c);
    goldBright = c(0xffefd08a, 0xffefc254);
    goldPressed = c(0xffb8903f, 0xffc99a2a);
    onGold = juce::Colour(0xff111113);
    wave = c(0xffaeaeb5, 0xff5a5a62);
    marker = c(0xffe4e4e8, 0xff26262a);
    doubt = juce::Colour(0xfff2a81d); // ambar
    doubtText = c(0xfff6bd55, 0xff141416);
    error = c(0xffff8a80, 0xffb3261e);
    ink = c(0xffffffff, 0xff000000); // velos translucidos
    accentText = darkTheme ? goldBright : text; // en claro no hay texto dorado
    accentLine = c(0xffe8c474, 0xffc28a00);
    focus = darkTheme ? goldBright : juce::Colour(0xff1d5fd1);
}
} // namespace colour

// Fuente del sistema (no se incluye ninguna).
inline juce::Font uiFont(float height, bool bold = false) {
#if JUCE_MAC
    const juce::String name(".AppleSystemUIFont");
#elif JUCE_WINDOWS
    const juce::String name("Segoe UI");
#else
    const juce::String name(juce::Font::getDefaultSansSerifFontName());
#endif
    return juce::Font(juce::FontOptions(name, height, bold ? juce::Font::bold : juce::Font::plain));
}

// Rectangulo de esquinas continuas (la curva empieza antes que en un arco circular).
inline juce::Path squircle(juce::Rectangle<float> r, float radius) {
    const float k = juce::jmin(radius * 1.5f, r.getWidth() / 2, r.getHeight() / 2), c = k * 0.34f;
    const float l = r.getX(), t = r.getY(), right = r.getRight(), b = r.getBottom();
    juce::Path p;
    p.startNewSubPath(l + k, t);
    p.lineTo(right - k, t);
    p.cubicTo(right - c, t, right, t + c, right, t + k);
    p.lineTo(right, b - k);
    p.cubicTo(right, b - c, right - c, b, right - k, b);
    p.lineTo(l + k, b);
    p.cubicTo(l + c, b, l, b - c, l, b - k);
    p.lineTo(l, t + k);
    p.cubicTo(l, t + c, l + c, t, l + k, t);
    p.closeSubPath();
    return p;
}

// Panel de cristal. Se dibuja sobre una imagen en cache: sombra y brillo no se recalculan por cuadro.
inline void drawGlass(juce::Graphics& g, juce::Rectangle<int> bounds, float radius) {
    const auto r = bounds.toFloat();
    const auto path = squircle(r, radius);
    juce::DropShadow(juce::Colours::black.withAlpha(colour::dark ? 0.5f : 0.14f), 18, {0, 5}).drawForPath(g, path);
    g.setColour(colour::panel.withAlpha(0.92f));
    g.fillPath(path);
    g.setGradientFill({juce::Colours::white.withAlpha(colour::dark ? 0.07f : 0.7f), r.getX(), r.getY(),
                       juce::Colours::white.withAlpha(colour::dark ? 0.015f : 0.2f), r.getX(), r.getBottom(), false});
    g.fillPath(path);
    g.setColour(colour::ink.withAlpha(colour::dark ? 0.16f : 0.1f));
    g.strokePath(squircle(r.reduced(0.5f), radius), juce::PathStrokeType(1.0f));
}

class Theme : public juce::LookAndFeel_V4 {
public:
    Theme() {
        if (colour::text.isTransparent()) colour::use(true);
        apply();
    }
    // Vuelve a copiar los colores del tema a los componentes de JUCE.
    void apply() {
        setColour(juce::ResizableWindow::backgroundColourId, colour::background);
        setColour(juce::TextButton::textColourOffId, colour::text);
        setColour(juce::TextButton::textColourOnId, colour::text);
        setColour(juce::Label::textColourId, colour::text);
        setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::TextEditor::textColourId, colour::text);
        setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        setColour(juce::TextEditor::focusedOutlineColourId, colour::focus);
        setColour(juce::TextEditor::highlightColourId, colour::gold.withAlpha(0.35f));
        setColour(juce::CaretComponent::caretColourId, colour::text);
        setColour(juce::ComboBox::backgroundColourId, colour::ink.withAlpha(0.09f));
        setColour(juce::ComboBox::textColourId, colour::text);
        setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        setColour(juce::ComboBox::arrowColourId, colour::dim);
        setColour(juce::ComboBox::focusedOutlineColourId, colour::focus);
        setColour(juce::PopupMenu::backgroundColourId, colour::panel);
        setColour(juce::PopupMenu::textColourId, colour::text);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, colour::ink.withAlpha(0.14f));
        setColour(juce::PopupMenu::highlightedTextColourId, colour::text);
        setColour(juce::Slider::thumbColourId, colour::text);
        setColour(juce::Slider::trackColourId, colour::dim);
        setColour(juce::Slider::backgroundColourId, colour::content);
        setColour(juce::ScrollBar::thumbColourId, colour::faint);
        setColour(juce::ProgressBar::backgroundColourId, colour::content);
        setColour(juce::ProgressBar::foregroundColourId, colour::line);
        setColour(juce::ToggleButton::textColourId, colour::text);
        setColour(juce::ToggleButton::tickColourId, colour::text);
        setColour(juce::ToggleButton::tickDisabledColourId, colour::faint);
        setColour(juce::PopupMenu::headerTextColourId, colour::dim);
        setColour(juce::TooltipWindow::backgroundColourId, colour::panel);
        setColour(juce::TooltipWindow::textColourId, colour::text);
    }

    juce::Font getTextButtonFont(juce::TextButton& b, int) override {
        return b.getProperties().contains("primary") ? uiFont(17.0f, true) : uiFont(13.5f);
    }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return uiFont(13.5f); }
    juce::Font getPopupMenuFont() override { return uiFont(14.0f); }
    juce::Font getLabelFont(juce::Label& l) override { return l.getFont(); }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override {
        const auto area = b.getLocalBounds().toFloat().reduced(1.0f);
        const auto path = squircle(area, 9.0f);
        if (b.getProperties().contains("primary") && b.isEnabled()) {
            g.setColour(down ? colour::goldPressed : over ? colour::goldBright : colour::gold);
        } else {
            const float alpha = !b.isEnabled() ? 0.035f : b.getToggleState() ? (colour::dark ? 0.26f : 0.16f)
                                : down ? 0.2f : over ? 0.15f : colour::dark ? 0.09f : 0.075f;
            g.setColour(colour::ink.withAlpha(alpha));
        }
        g.fillPath(path);
        if (b.getToggleState()) { // el estado no depende solo del color: borde
            g.setColour(colour::ink.withAlpha(0.45f));
            g.strokePath(path, juce::PathStrokeType(1.0f));
        }
        if (b.hasKeyboardFocus(false)) {
            g.setColour(colour::focus);
            g.strokePath(path, juce::PathStrokeType(2.0f));
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override {
        const bool primary = b.getProperties().contains("primary");
        g.setColour(!b.isEnabled() ? colour::faint : primary ? colour::onGold : colour::text);
        g.setFont(getTextButtonFont(b, b.getHeight()));
        const auto check = b.getProperties().contains("check") && b.getToggleState() ? juce::String::fromUTF8("✓ ") : juce::String();
        g.drawFittedText(check + b.getButtonText(), b.getLocalBounds().reduced(3, 1), juce::Justification::centred, 2, 0.85f);
    }
};

} // namespace pipoapp
