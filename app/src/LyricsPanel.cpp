#include "LyricsPanel.h"

#include "Text.h"
#include "Theme.h"

namespace pipoapp {
namespace {

constexpr int kTimeColumn = 68, kRowHeight = 23;

void dottedUnderline(juce::Graphics& g, float x, float width, float y) {
    for (float at = x; at < x + width - 1; at += 4.0f) g.fillRect(at, y, 2.0f, 1.6f);
}

float textWidth(const juce::Font& font, const juce::String& text) { return juce::GlyphArrangement::getStringWidth(font, text); }

} // namespace

LyricsPane::LyricsPane(Controller& controller) : controller_(controller) {
    const auto button = [this](juce::TextButton& b, const char* text, const char* name, std::function<void()> click) {
        b.setButtonText(tx(text));
        b.setTitle(tx(name));
        b.setTooltip(tx(name));
        b.onClick = std::move(click);
        addChildComponent(b);
    };
    button(download_, "Descargar IA de letra (≈550 MB)", "Descargar la IA de letra. Es lo único que usa internet.",
           [this] { controller_.downloadLyricsModel(); });
    button(restart_, "Empezar de nuevo", "Tirar lo descargado y empezar otra vez", [this] { controller_.downloadLyricsModel(true); });
    button(choose_, "Ya la tengo: elegir archivo…", "Usar el archivo del modelo que ya descargaste",
           [this] { if (onChooseModel) onChooseModel(); });
    button(transcribe_, "Sacar la letra", "Escuchar la canción y escribir la letra (tarda unos minutos)",
           [this] { controller_.transcribe(); });
    button(remove_, "Quitar la IA (libera 550 MB)", "Borrar el modelo descargado", [this] { controller_.removeLyricsModel(); });
    button(cancel_, "Cancelar", "Cancelar", [this] { controller_.cancelLyrics(); });
    button(edit_, "Editar", "Corregir el texto de la línea (Intro o doble clic)", [this] { startEdit(); });
    button(split_, "Partir", "Partir la línea donde está el cursor", [this] { split(); });
    button(join_, "Unir", "Unir con la línea siguiente", [this] {
        finishEdit(true);
        controller_.joinLyricLine(selectedLine());
    });
    button(delete_, "Borrar", "Borrar la línea", [this] { deleteKeyPressed(0); });
    button(earlier_, "−0,1 s", "Adelantar 0,1 segundos", [this] { shift(-0.1); });
    button(later_, "+0,1 s", "Retrasar 0,1 segundos", [this] { shift(0.1); });
    button(here_, "Aquí", "La línea empieza donde está ahora el cursor", [this] {
        finishEdit(true);
        controller_.setLyricLineStart(selectedLine(), juce::jmax(0.0, controller_.player().position()));
    });
    button(all_, "Toda", "Mover toda la letra a la vez, no solo la línea elegida", [this] {
        all_.setToggleState(!all_.getToggleState(), juce::dontSendNotification);
        update();
    });
    all_.getProperties().set("check", true);
    button(paste_, "Pegar letra…", "Pegar la letra correcta y colocarla en sus tiempos",
           [this] { if (onPaste) onPaste(); });
    button(more_, "Más ▾", "Exportar la letra y otras acciones", [this] { showMore(); });

    button(hidden_, "", "Recuperar las líneas quitadas por parecer repetidas (se puede deshacer)", [this] {
        finishEdit(true);
        controller_.restoreRemovedLyrics();
    });
    list_.setModel(this);
    list_.setRowHeight(kRowHeight);
    list_.setTitle("Letra");
    list_.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list_.onScrolled = [this] { finishEdit(true); };
    addChildComponent(list_);
    editor_.setTitle(tx("Texto de la línea"));
    editor_.onReturnKey = [this] { finishEdit(true); };
    editor_.onEscapeKey = [this] { finishEdit(false); };
    addChildComponent(editor_);
    for (auto* l : {&text_, &error_}) {
        l->setJustificationType(juce::Justification::centred);
        l->setMinimumHorizontalScale(0.85f);
        addChildComponent(*l);
    }
    bar_.setTitle("Avance");
    bar_.setPercentageDisplay(false); // va escrito encima
    addChildComponent(bar_);
}

bool LyricsPane::showList() const {
    return data_.lyrics && !data_.lyrics->lines.empty() && data_.lyricsJob == LyricsJob::none;
}

void LyricsPane::setData(const Snapshot& snapshot, bool result) {
    const bool other = snapshot.lyrics != data_.lyrics;
    if (other && editing_ >= 0) finishEdit(false); // la letra cambio por debajo (deshacer, otra cancion)
    data_ = snapshot;
    result_ = result;
    places_ = viewLyrics(data_, result_);
    editor_.applyColourToAllText(colour::text);
    if (other) {
        list_.updateContent();
        currentLine_ = -2;
    }
    update();
    setTime(time_);
    list_.repaint();
}

void LyricsPane::update() {
    const bool list = showList();
    const bool busy = data_.lyricsJob != LyricsJob::none;
    const bool model = data_.lyricsModel, partial = data_.lyricsPartial > 0;
    const bool song = data_.song != nullptr, able = data_.lyricsAvailable;
    list_.setVisible(list);
    for (auto* b : {&edit_, &split_, &join_, &delete_, &earlier_, &later_, &here_, &all_, &paste_, &more_}) b->setVisible(list);
    const int row = selectedLine();
    const bool picked = list && row >= 0 && row < getNumRows();
    const bool everything = all_.getToggleState();
    for (auto* b : {&edit_, &split_, &delete_, &here_}) b->setEnabled(picked);
    join_.setEnabled(picked && row + 1 < getNumRows());
    earlier_.setEnabled(picked || everything);
    later_.setEnabled(picked || everything);
    paste_.setEnabled(data_.lyrics && !data_.lyrics->heard.empty());
    const int removed = list && data_.lyrics ? static_cast<int>(data_.lyrics->hidden.size()) : 0;
    hidden_.setVisible(removed > 0);
    if (removed > 0)
        hidden_.setButtonText(removed == 1 ? tx("Se quitó 1 línea que parecía repetida. Mostrar")
                                           : tx("Se quitaron ") + juce::String(removed) + tx(" líneas que parecían repetidas. Mostrar"));

    cancel_.setVisible(busy);
    bar_.setVisible(busy);
    download_.setVisible(!list && !busy && able && !model);
    restart_.setVisible(!list && !busy && able && !model && partial);
    choose_.setVisible(!list && !busy && able && !model);
    transcribe_.setVisible(!list && !busy && able && model && song);
    remove_.setVisible(!list && !busy && able && model);
    const auto size = controller_.config().lyricsModel.size;
    download_.setButtonText(partial ? tx("Continuar descarga (") + juce::String(data_.lyricsPartial / 1000000) + " de " +
                                          juce::String(size / 1000000) + " MB)"
                                    : tx("Descargar IA de letra (≈550 MB)"));

    juce::String text;
    switch (data_.lyricsJob) {
        case LyricsJob::downloading:
            text = tx("Descargando la IA de letra… Puedes seguir trabajando. Si cancelas, se puede continuar luego.");
            break;
        case LyricsJob::installing: text = tx("Comprobando el archivo…"); break;
        case LyricsJob::waiting: text = tx("Esperando a que termine otra ventana de pipoTempoIA…"); break;
        case LyricsJob::transcribing:
            text = tx("Sacando la letra… Tarda unos minutos. La canción no sale de tu ordenador.");
            break;
        case LyricsJob::none:
            if (list) break;
            if (!able) text = tx("Esta versión no incluye la IA de letra.");
            else if (!model)
                text = tx("Para sacar la letra hace falta una IA que se descarga una sola vez (≈550 MB).\n"
                          "La canción no sale de tu ordenador: todo se hace aquí.");
            else if (!song) text = tx("La IA de letra está lista. Abre una canción.");
            else text = tx("La IA escucha la canción y escribe la letra. Todo ocurre en tu ordenador.\n"
                           "Se equivoca al cantar: después puedes pegar la letra correcta.");
            break;
    }
    text_.setVisible(!list);
    text_.setFont(uiFont(13.0f));
    text_.setColour(juce::Label::textColourId, colour::text);
    text_.setText(text, juce::dontSendNotification);
    error_.setFont(uiFont(12.5f, true));
    error_.setColour(juce::Label::textColourId, colour::error);
    const bool error = !list && !busy && data_.lyricsError.isNotEmpty();
    error_.setVisible(error);
    error_.setText(error ? tx("⚠ ") + data_.lyricsError : juce::String(), juce::dontSendNotification);
    error_.setTooltip(data_.lyricsError);
    tick();
    resized();
}

void LyricsPane::tick() {
    progress_ = data_.lyricsJob == LyricsJob::waiting ? -1.0 : controller_.lyricsProgress();
    // El tanto por ciento tambien va escrito: la barra sola se actualiza con retraso.
    const auto percent = juce::String(juce::roundToInt(juce::jmax(0.0, progress_) * 100)) + " %";
    if (data_.lyricsJob == LyricsJob::downloading)
        text_.setText(tx("Descargando la IA de letra: ") + percent + tx(". Puedes seguir trabajando.\nSi cancelas, se puede continuar luego."),
                      juce::dontSendNotification);
    else if (data_.lyricsJob == LyricsJob::transcribing)
        text_.setText(tx("Sacando la letra: ") + percent + tx(". La canción no sale de tu ordenador."), juce::dontSendNotification);
}

void LyricsPane::resized() {
    auto r = getLocalBounds();
    if (showList()) {
        auto row = r.removeFromTop(26);
        const auto left = [&row](juce::Component& c, int width, int gap) {
            c.setBounds(row.removeFromLeft(width));
            row.removeFromLeft(gap);
        };
        const auto right = [&row](juce::Component& c, int width, int gap) {
            c.setBounds(row.removeFromRight(width));
            row.removeFromRight(gap);
        };
        right(more_, 62, 4);
        right(paste_, 98, 8);
        left(edit_, 56, 3);
        left(split_, 52, 3);
        left(join_, 46, 3);
        left(delete_, 56, 10);
        left(earlier_, 54, 3);
        left(later_, 54, 3);
        left(here_, 46, 3);
        left(all_, 62, 0);
        r.removeFromTop(3);
        if (hidden_.isVisible()) {
            hidden_.setBounds(r.removeFromBottom(24).removeFromLeft(380));
            r.removeFromBottom(3);
        }
        list_.setBounds(r);
        return;
    }
    r = r.withSizeKeepingCentre(r.getWidth(), juce::jmin(r.getHeight(), 132));
    text_.setBounds(r.removeFromTop(44));
    r.removeFromTop(4);
    if (data_.lyricsJob != LyricsJob::none) {
        bar_.setBounds(r.removeFromTop(16).withSizeKeepingCentre(juce::jmin(420, r.getWidth()), 16));
        r.removeFromTop(10);
        cancel_.setBounds(r.removeFromTop(30).withSizeKeepingCentre(110, 30));
        return;
    }
    auto buttons = r.removeFromTop(32);
    std::vector<std::pair<juce::Button*, int>> shown;
    const std::pair<juce::Button*, int> all[] = {{&transcribe_, 160}, {&download_, 270}, {&restart_, 140},
                                                 {&choose_, 210}, {&remove_, 220}};
    int width = -8;
    for (const auto& [b, w] : all)
        if (b->isVisible()) shown.push_back({b, w}), width += w + 8;
    auto at = buttons.withSizeKeepingCentre(juce::jmin(width, buttons.getWidth()), 32);
    for (const auto& [b, w] : shown) {
        b->setBounds(at.removeFromLeft(w));
        at.removeFromLeft(8);
    }
    r.removeFromTop(6);
    error_.setBounds(r.removeFromTop(36));
}

void LyricsPane::setTime(double viewTime) {
    time_ = viewTime;
    const int at = viewLineAt(places_, viewTime);
    int line = -1, word = -1;
    if (at >= 0) {
        const auto& place = places_[static_cast<std::size_t>(at)];
        line = place.line;
        for (const auto& w : place.words)
            if (viewTime >= w.start) word = viewTime < w.end + 0.15 ? w.word : -1;
    }
    if (line == currentLine_ && word == currentWord_) return;
    const bool moved = line != currentLine_;
    currentLine_ = line;
    currentWord_ = word;
    if (moved && line >= 0 && editing_ < 0 && controller_.player().isPlaying()) list_.scrollToEnsureRowIsOnscreen(line);
    list_.repaint();
}

void LyricsPane::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
    if (!data_.lyrics || row < 0 || row >= getNumRows()) return;
    const auto& line = data_.lyrics->lines[static_cast<std::size_t>(row)];
    const bool current = row == currentLine_;
    const auto area = juce::Rectangle<float>(0, 0, static_cast<float>(width), static_cast<float>(height)).reduced(0, 1);
    if (selected || current) {
        g.setColour(colour::ink.withAlpha(selected ? 0.13f : 0.06f));
        g.fillRoundedRectangle(area, 5);
    }
    if (current) {
        g.setColour(colour::accentLine);
        g.fillRoundedRectangle(area.withWidth(3.0f), 1.5f);
    }
    // Tiempo en esta vista.
    int times = 0;
    double first = -1;
    for (const auto& p : places_)
        if (p.line == row) {
            if (first < 0) first = p.start;
            ++times;
        }
    g.setFont(uiFont(12.0f, !line.timed()));
    g.setColour(line.timed() ? colour::dim : colour::doubtText);
    const auto when = !line.timed() ? tx("⚠ sin hora") : times == 0 ? tx("cortada")
                      : clockText(first) + (times > 1 ? tx(" ×") + juce::String(times) : juce::String());
    g.drawText(when, 8, 0, kTimeColumn - 8, height, juce::Justification::centredLeft, false);

    auto font = uiFont(14.0f);
    float total = 0;
    const float space = textWidth(font, "x x") - textWidth(font, "xx");
    for (const auto& w : line.words) total += textWidth(font, w.text) + space;
    const float room = static_cast<float>(width - kTimeColumn - 8);
    if (total > room) font = uiFont(juce::jmax(11.0f, 14.0f * room / total));
    const float scale = total > room ? font.getHeight() / 14.0f : 1.0f;
    float x = static_cast<float>(kTimeColumn);
    g.setFont(font);
    for (int i = 0; i < static_cast<int>(line.words.size()); ++i) {
        const auto& word = line.words[static_cast<std::size_t>(i)];
        const float w = textWidth(font, word.text);
        const bool now = current && i == currentWord_;
        if (now) {
            g.setColour(colour::gold);
            g.fillRoundedRectangle(x - 3, 2.0f, w + 6, static_cast<float>(height) - 4, 4);
        }
        g.setColour(now ? colour::onGold : line.timed() ? colour::text : colour::dim);
        g.drawText(word.text, juce::Rectangle<float>(x, 0, w + 4, static_cast<float>(height)), juce::Justification::centredLeft, false);
        if (word.doubtful()) { // no depende del color: subrayado de puntos
            g.setColour(now ? colour::onGold : colour::doubt);
            dottedUnderline(g, x, w, static_cast<float>(height) - 4.0f);
        }
        x += w + space * scale;
    }
}

juce::String LyricsPane::getNameForRow(int row) {
    return data_.lyrics && row >= 0 && row < getNumRows() ? data_.lyrics->lines[static_cast<std::size_t>(row)].text() : juce::String();
}

juce::String LyricsPane::getTooltipForRow(int row) {
    if (!data_.lyrics || row < 0 || row >= getNumRows()) return {};
    const auto& line = data_.lyrics->lines[static_cast<std::size_t>(row)];
    if (!line.timed()) return tx("Sin hora: pon el cursor donde empieza y pulsa «Aquí».");
    for (const auto& w : line.words)
        if (w.doubtful()) return tx("Subrayado de puntos: la IA no está segura de esa palabra.");
    return {};
}

void LyricsPane::listBoxItemClicked(int row, const juce::MouseEvent&) {
    finishEdit(true);
    if (!data_.lyrics || row < 0 || row >= getNumRows()) return;
    const auto& line = data_.lyrics->lines[static_cast<std::size_t>(row)];
    if (line.timed()) controller_.player().seek(line.start + 0.001);
}

void LyricsPane::listBoxItemDoubleClicked(int row, const juce::MouseEvent&) {
    list_.selectRow(row);
    startEdit();
}

void LyricsPane::selectedRowsChanged(int row) {
    if (editing_ >= 0 && row != editing_) finishEdit(true);
    update();
}

void LyricsPane::selectLine(int line) {
    list_.selectRow(line);
    update();
}

void LyricsPane::startEdit() {
    const int row = selectedLine();
    if (!showList() || row < 0 || row >= getNumRows()) return;
    list_.scrollToEnsureRowIsOnscreen(row);
    editing_ = row;
    editor_.setFont(uiFont(14.0f));
    editor_.setText(data_.lyrics->lines[static_cast<std::size_t>(row)].text(), false);
    editor_.applyColourToAllText(colour::text);
    editor_.setColour(juce::TextEditor::backgroundColourId, colour::panel);
    auto bounds = list_.getRowPosition(row, true).translated(list_.getX(), list_.getY());
    editor_.setBounds(bounds.withTrimmedLeft(kTimeColumn - 6).withSizeKeepingCentre(bounds.getWidth() - kTimeColumn - 6, 24));
    editor_.setVisible(true);
    editor_.toFront(false);
    editor_.grabKeyboardFocus();
    editor_.moveCaretToEnd();
}

void LyricsPane::finishEdit(bool apply) {
    if (editing_ < 0) return;
    const int row = editing_;
    editing_ = -1;
    const auto text = editor_.getText();
    editor_.setVisible(false);
    if (apply) controller_.editLyricLine(row, text);
}

void LyricsPane::split() {
    if (editing_ < 0) { // primero hay que decir donde
        startEdit();
        return;
    }
    const int row = editing_, caret = editor_.getCaretPosition();
    const auto before = juce::StringArray::fromTokens(editor_.getText().substring(0, caret), " ", "").size();
    const auto text = editor_.getText();
    finishEdit(true);
    const bool inside = caret > 0 && caret < text.length();
    // Una palabra partida por el cursor se queda en la primera linea.
    if (inside) controller_.splitLyricLine(row, before);
}

void LyricsPane::deleteKeyPressed(int) {
    finishEdit(false);
    const int row = selectedLine();
    if (row >= 0) controller_.deleteLyricLine(row);
}

void LyricsPane::shift(double seconds) {
    finishEdit(true);
    if (all_.getToggleState()) controller_.shiftLyrics(-1, seconds);
    else if (selectedLine() >= 0) controller_.shiftLyrics(selectedLine(), seconds);
}

bool LyricsPane::keyPressed(const juce::KeyPress& key) {
    if (key.isKeyCode(juce::KeyPress::returnKey) && showList()) {
        startEdit();
        return true;
    }
    return false;
}

void LyricsPane::showMore() {
    finishEdit(true);
    juce::PopupMenu menu;
    const juce::Component::SafePointer<LyricsPane> safe(this);
    const auto exports = [&](bool result) {
        const std::pair<LyricExport, const char*> items[] = {{LyricExport::lrc, "LRC (karaoke)…"},
                                                             {LyricExport::srt, "SRT (subtítulos)…"},
                                                             {LyricExport::chords, "Letra con acordes (TXT)…"}};
        for (const auto& [format, name] : items)
            menu.addItem(tx(name), [safe, format = format, result] {
                if (safe != nullptr && safe->onExport) safe->onExport(format, result);
            });
    };
    if (data_.result) {
        menu.addSectionHeader(tx("Exportar con los tiempos del resultado"));
        exports(true);
    }
    menu.addSectionHeader(tx(data_.result ? "Con los tiempos de la canción original" : "Exportar (tiempos de la canción original)"));
    exports(false);
    menu.addItem(tx("Solo el texto (TXT)…"), [safe] {
        if (safe != nullptr && safe->onExport) safe->onExport(LyricExport::txt, false);
    });
    menu.addSeparator();
    menu.addItem(tx("Volver a sacar la letra"), data_.lyricsModel, false, [safe] {
        if (safe != nullptr) safe->controller_.transcribe();
    });
    menu.addItem(tx("Borrar toda la letra"), [safe] {
        if (safe != nullptr) safe->controller_.clearLyrics();
    });
    menu.addItem(tx("Quitar la IA descargada (libera 550 MB)"), data_.lyricsModel, false, [safe] {
        if (safe != nullptr) safe->controller_.removeLyricsModel();
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(more_).withParentComponent(getTopLevelComponent()));
}

// --- Pegar ---

PasteSheet::PasteSheet() {
    setTitle("Pegar la letra correcta");
    setWantsKeyboardFocus(true);
    title_.setText(tx("Pegar la letra correcta"), juce::dontSendNotification);
    hint_.setText(tx("Una línea por frase. Si el coro se canta dos veces, escríbelo dos veces. Los acordes y títulos "
                     "como «Coro:» se ignoran.\nLo que no se reconozca quedará marcado sin hora. Se puede deshacer."),
                  juce::dontSendNotification);
    hint_.setMinimumHorizontalScale(0.85f);
    addAndMakeVisible(title_);
    addAndMakeVisible(hint_);
    editor_.setTitle("Letra");
    editor_.setMultiLine(true, false);
    editor_.setReturnKeyStartsNewLine(true);
    editor_.setScrollbarsShown(true);
    editor_.onEscapeKey = [this] { close(); };
    addAndMakeVisible(editor_);
    const auto button = [this](juce::TextButton& b, const char* text, std::function<void()> click) {
        b.setButtonText(tx(text));
        b.setTitle(tx(text));
        b.onClick = std::move(click);
        addAndMakeVisible(b);
    };
    button(clipboard_, "Pegar del portapapeles", [this] {
        editor_.grabKeyboardFocus();
        editor_.pasteFromClipboard();
    });
    button(cancel_, "Cancelar", [this] { close(); });
    button(accept_, "Colocar la letra", [this] {
        const auto text = editor_.getText();
        if (text.trim().isEmpty()) return;
        close();
        if (onAccept) onAccept(text);
    });
    accept_.getProperties().set("primary", true);
}

void PasteSheet::open() {
    title_.setFont(uiFont(18.0f, true));
    title_.setColour(juce::Label::textColourId, colour::text);
    hint_.setFont(uiFont(12.5f));
    hint_.setColour(juce::Label::textColourId, colour::dim);
    editor_.setFont(uiFont(14.0f));
    editor_.setColour(juce::TextEditor::backgroundColourId, colour::content);
    editor_.setColour(juce::TextEditor::outlineColourId, colour::line);
    editor_.clear();
    editor_.applyColourToAllText(colour::text);
    setVisible(true);
    toFront(true);
    if (isShowing()) editor_.grabKeyboardFocus();
}

void PasteSheet::paint(juce::Graphics& g) {
    g.fillAll(juce::Colours::black.withAlpha(colour::dark ? 0.6f : 0.35f));
    const auto box = getLocalBounds().withSizeKeepingCentre(juce::jmin(620, getWidth() - 40), juce::jmin(500, getHeight() - 40));
    g.setColour(colour::panel);
    g.fillPath(squircle(box.toFloat(), 16));
    g.setColour(colour::line);
    g.strokePath(squircle(box.toFloat(), 16), juce::PathStrokeType(1.0f));
}

void PasteSheet::resized() {
    auto r = getLocalBounds().withSizeKeepingCentre(juce::jmin(620, getWidth() - 40), juce::jmin(500, getHeight() - 40)).reduced(18, 14);
    title_.setBounds(r.removeFromTop(26));
    hint_.setBounds(r.removeFromTop(52));
    auto buttons = r.removeFromBottom(32);
    r.removeFromBottom(10);
    editor_.setBounds(r);
    accept_.setBounds(buttons.removeFromRight(160));
    buttons.removeFromRight(8);
    cancel_.setBounds(buttons.removeFromRight(100));
    clipboard_.setBounds(buttons.removeFromLeft(180));
}

bool PasteSheet::keyPressed(const juce::KeyPress& key) {
    if (key.isKeyCode(juce::KeyPress::escapeKey)) close();
    return true; // los atajos de la ventana no actuan por debajo
}

} // namespace pipoapp
