#include "PluginEditor.h"

#include "Export.h"
#include "Review.h"
#include "Text.h"

// Tecla de atajos como la llama cada sistema.
#if JUCE_MAC
#define PIPO_COMMAND "Cmd o Ctrl"
#else
#define PIPO_COMMAND "Ctrl"
#endif

namespace pipoapp {

DragTile::DragTile() {
    setTitle("Arrastrar el resultado a una pista");
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
}

void DragTile::setFiles(const juce::Array<juce::File>& files) {
    files_ = files;
    juce::StringArray names;
    for (const auto& f : files_) names.add(f.getFileName());
    setTooltip(names.isEmpty() ? tx("Primero pulsa Procesar.") : names.joinIntoString("\n"));
    setDescription(names.joinIntoString(", "));
    repaint();
}

void DragTile::paint(juce::Graphics& g) {
    const auto area = getLocalBounds().toFloat().reduced(1.0f);
    const bool ready = !files_.isEmpty();
    const auto path = squircle(area, 10.0f);
    g.setColour(juce::Colours::white.withAlpha(ready ? 0.1f : 0.03f));
    g.fillPath(path);
    juce::Path dashed;
    const float dashes[] = {5.0f, 4.0f};
    juce::PathStrokeType(1.3f).createDashedStroke(dashed, path, dashes, 2);
    g.setColour(ready ? colour::text.withAlpha(0.7f) : colour::line);
    g.fillPath(dashed);
    g.setColour(ready ? colour::text : colour::dim);
    g.setFont(uiFont(14.0f, true));
    const auto text = !ready ? tx("Aún no hay resultado")
                             : files_.size() == 1 ? tx("⠿  Arrastra a una pista")
                                                  : tx("⠿  Arrastra las ") + juce::String(files_.size()) + " pistas";
    g.drawFittedText(text, getLocalBounds().reduced(6), juce::Justification::centred, 2);
}

void DragTile::mouseDrag(const juce::MouseEvent& e) {
    if (dragging_ || files_.isEmpty() || !isEnabled() || e.getDistanceFromDragStart() < 6) return;
    juce::StringArray paths;
    for (const auto& f : files_)
        if (f.existsAsFile()) paths.add(f.getFullPathName());
    if (paths.isEmpty()) return;
    dragging_ = true;
    if (onDragStarted) onDragStarted();
    juce::DragAndDropContainer::performExternalDragDropOfFiles(paths, false, this);
}

PluginEditor::PluginEditor(PluginProcessor& processor)
    : AudioProcessorEditor(processor), processor_(processor), controller_(processor.controller()),
      preferences_(processor.controller().config().dataFolder), panel_(processor.controller(), preferences_) {
    setLookAndFeel(&theme_);
    tooltips_.setLookAndFeel(&theme_);

    const auto button = [this](juce::TextButton& b, const char* text, const char* name, std::function<void()> click) {
        b.setButtonText(tx(text));
        b.setTitle(tx(name));
        b.setTooltip(tx(name));
        b.onClick = std::move(click);
        addAndMakeVisible(b);
    };
    const auto label = [this](juce::Label& l, const char* text, float size, juce::Colour c, bool bold = false) {
        l.setText(tx(text), juce::dontSendNotification);
        l.setFont(uiFont(size, bold));
        l.setColour(juce::Label::textColourId, c);
        l.getProperties().set("tono", c == colour::dim ? 1 : 0); // para repintar al cambiar de tema
        l.setMinimumHorizontalScale(0.8f);
        l.setBorderSize({0, 0, 0, 0});
        addAndMakeVisible(l);
    };

    button(open_, "Abrir canción…", "Abrir una canción (WAV, AIFF, MP3 o FLAC)", [this] { chooseSong(); });
    label(songName_, "", 14.0f, colour::text, true);
    label(songInfo_, "", 12.0f, colour::dim);
    button(viewOriginal_, "Canción original", "Ver y escuchar la canción original (tecla A)", [this] { setViewResult(false); });
    button(viewResult_, "Resultado", "Ver y escuchar el resultado (tecla A)", [this] { setViewResult(true); });
    button(undo_, "Deshacer", "Deshacer (" PIPO_COMMAND " + Z)", [this] { undo(false); });
    button(redo_, "Rehacer", "Rehacer (Mayús + " PIPO_COMMAND " + Z)", [this] { undo(true); });
    button(restore_, "Restaurar todo", "Quitar todas las correcciones y recortes", [this] { controller_.restoreAll(); refresh(); });

    addAndMakeVisible(waveform_);
    addAndMakeVisible(tempo_);
    strip_.backed = true;
    addChildComponent(strip_);
    const auto seek = [this](double viewTime) {
        controller_.player().seek(waveform_.model().toSource(viewTime));
    };
    waveform_.onSeek = seek;
    tempo_.onSeek = seek;
    waveform_.onAxisChanged = [this] {
        zoomTargetLength_ = 0;
        axisChanged();
        refresh(); // la ayuda y los botones dependen del zoom
    };
    waveform_.onSelectionChanged = [this] { updateContext(); };
    waveform_.onMoveMarker = [this](int i, double t) { controller_.moveBeat(i, t); refresh(); };
    waveform_.onAddMarker = [this](double t) { controller_.addBeat(t); refresh(); };
    waveform_.onDeleteMarker = [this](int i) { controller_.deleteBeat(i); refresh(); };
    waveform_.onResetMarker = [this](int i) { controller_.resetBeat(i); refresh(); };
    waveform_.onSetOne = [this](int i) { controller_.setOne(i); refresh(); };
    waveform_.onDeleteSelection = [this] { clip(ClipOp::Type::remove); };
    waveform_.onMoveBarFix = [this](double id, int beat) { controller_.moveBarFix(id, beat); refresh(); };
    waveform_.onAddBarFix = [this](int beat, int action, int count) {
        controller_.addBarFix(beat, action, count);
        panel_.show(PanelTab::review);
        refresh();
    };
    const auto here = [this](juce::TextButton& b, int action) {
        const int marker = waveform_.selectedMarker();
        if (marker < 0) return;
        waveform_.barFixMenu(marker, action)
            .showMenuAsync(juce::PopupMenu::Options().withTargetComponent(b).withParentComponent(this));
    };
    button(extendHere_, "Agrandar…", "Agrandar el compás repitiendo audio desde el pulso elegido", [this, here] { here(extendHere_, 2); });
    button(cutHere_, "Recortar…", "Quitar tiempos desde el pulso elegido", [this, here] { here(cutHere_, 1); });
    waveform_.snapToOnset = [this](double t, double window) { return controller_.snapToOnset(t, window); };
    addAndMakeVisible(scroll_);
    scroll_.setTitle("Desplazar la vista");
    scroll_.setAutoHide(false);
    scroll_.addListener(this);

    button(one_, "Este es el 1", "El marcador elegido es el primer tiempo del compás (tecla 1)",
           [this] { if (const int i = waveform_.selectedMarker(); i >= 0) waveform_.onSetOne(i); });
    button(deleteMarker_, "Borrar", "Borrar el marcador elegido (tecla Suprimir)",
           [this] { if (const int i = waveform_.selectedMarker(); i >= 0) waveform_.onDeleteMarker(i); });
    button(resetMarker_, "Restablecer", "Devolver el marcador elegido a donde se detectó",
           [this] { if (const int i = waveform_.selectedMarker(); i >= 0) waveform_.onResetMarker(i); });
    button(resetAll_, "Restablecer todos", "Quitar todas las correcciones de pulsos", [this] { controller_.resetBeats(); refresh(); });
    button(trim_, "Recortar", "Dejar solo la selección", [this] { clip(ClipOp::Type::trim); });
    button(cut_, "Borrar", "Borrar la selección y juntar lo que queda", [this] { clip(ClipOp::Type::remove); });
    button(silence_, "Silencio", "Silenciar la selección", [this] { clip(ClipOp::Type::silence); });
    button(quieter_, "−3 dB", "Bajar 3 dB el volumen de la selección", [this] { clip(ClipOp::Type::gain, -3); });
    button(louder_, "+3 dB", "Subir 3 dB el volumen de la selección", [this] { clip(ClipOp::Type::gain, 3); });
    button(fadeIn_, "Aparecer", "Fundido de entrada en la selección", [this] { clip(ClipOp::Type::fadeIn); });
    button(fadeOut_, "Desvanecer", "Fundido de salida en la selección", [this] { clip(ClipOp::Type::fadeOut); });
    button(marker_, "+ Marcador", "Poner un tempo o un compás donde está el cursor (o en los compases elegidos)", [this] {
        if (waveform_.barSelection()) return editSelectionTempo();
        addMarkerAt(waveform_.barAtView(waveform_.model().toView(controller_.player().position())));
    });
    button(tapHere_, "Marcar el 1 a mano", "Suena la canción y pulsas un botón en cada 1", [] {});
    pullUnit_.setTitle(tx("Jalar audio: hasta dónde llega"));
    pullUnit_.setTooltip(tx("Al arrastrar un golpe solo cambia el audio entre las dos líneas vecinas de esta medida"));
    pullUnit_.addItem(tx("Jalar: compás"), 1);
    pullUnit_.addItem(tx("Jalar: negra"), 2);
    pullUnit_.addItem(tx("Jalar: corchea"), 3);
    pullUnit_.setSelectedId(juce::jlimit(1, 3, preferences_.get("jalar", 2)), juce::dontSendNotification);
    pullUnit_.onChange = [this] {
        preferences_.set("jalar", pullUnit_.getSelectedId());
        waveform_.setPullUnit(pullBeats());
    };
    addChildComponent(pullUnit_);
    position_.setTitle(tx("Posición (compás.tiempo)"));
    position_.setTooltip(tx("Compás.tiempo. Escribe 87.3 y pulsa Intro para ir ahí"));
    position_.setEditable(true);
    position_.setJustificationType(juce::Justification::centred);
    position_.setFont(uiFont(14.0f, true));
    position_.onTextChange = [this] { goTo(position_.getText()); };
    addAndMakeVisible(position_);
    button(menu_, "Menú", "Tema, salida de audio y restaurar", [this] { showMenu(); });
    button(help_, "?", "Cómo se usa", [this] { showGuide(true); });
    addAndMakeVisible(lane_);
    lane_.onSeek = seek;
    addChildComponent(words_);
    words_.onSeek = seek;
    waveform_.onWarningClicked = [this] { panel_.show(PanelTab::review); };
    waveform_.barLimits = [this](double line) { return controller_.barLimits(line); };
    waveform_.magnetBar = [this](double t, double window) { return controller_.magnetBar(t, window); };
    waveform_.strongHits = [this](double from, double to) { return controller_.strongHits(from, to); };
    waveform_.onBarSelection = [this] {
        if (waveform_.barSelection() && waveform_.hasSelection()) waveform_.select(0, 0);
        barStrip_.stopEditing();
        updateBarStrip();
    };
    waveform_.onSectionRange = [this](double id, long long from, long long to) {
        controller_.resizeSection(id, from, to);
        hint(tx("Sección: compases ") + juce::String(shownBar(state_, from)) + " a " + juce::String(shownBar(state_, to - 1)) + ".");
        refresh();
    };
    waveform_.onPull = [this](double hit, double view, bool snapped) { pull(hit, view, snapped); };
    waveform_.onContext = [this](juce::Point<float> at) { showContext(at); };
    waveform_.onLaneDouble = [this](long long bar) { addMarkerAt(bar); };
    waveform_.onArrangeKey = [this] {
        const auto view = waveform_.model().toView(controller_.player().position());
        report(controller_.alignAt(view, pullBeats()), false);
        refresh();
    };
    waveform_.onMoveBar = [this](double line, double to) {
        double period = 0;
        for (std::size_t i = 0; i + 1 < state_.barLines.size(); ++i)
            if (state_.barLines[i].time <= line + 0.01)
                period = (state_.barLines[i + 1].time - state_.barLines[i].time) / juce::jmax(1, state_.barLines[i + 1].beat - state_.barLines[i].beat);
        if (controller_.moveBar(line, to) && period > 0 && std::abs(to - line) > 0.6 * period)
            hint(tx("Si el 1 está en otro golpe: botón derecho sobre él, «Este es el 1»."));
        refresh();
    };
    addAndMakeVisible(panel_);
    panel_.onLayoutChanged = [this] {
        resized();
        repaint();
    };
    panel_.review().onListen = [this](const juce::String& key, double from, double to) { listen(key, from, to); };
    panel_.review().onView = [this](bool result) { setViewResult(result); };
    panel_.review().onTap = [this](double from, double) { startTapping(from); };
    tapHere_.onClick = [this] { // desde donde se esta mirando, o desde el cursor
        const bool zoomed = axis_.length < axis_.duration - 0.5;
        startTapping(zoomed ? waveform_.model().toSource(axis_.start) : controller_.player().position());
    };
    panel_.chords().onNamingChanged = [this] { refresh(); };
    panel_.chords().onExportMidi = [this] { exportText(true); };
    panel_.chords().onExportSheet = [this] { exportText(false); };
    panel_.lyrics().onPaste = [this] { paste_.open(); };
    panel_.review().barOffset = [this]() -> long long { return state_.beats ? shownBar(state_, 1) - 1 : 0; };
    panel_.review().selectedBars = [this]() -> std::optional<std::pair<long long, long long>> {
        if (const auto chosen = waveform_.barSelection()) return std::pair{chosen->first, chosen->second - 1};
        const auto& model = waveform_.model();
        if (!model.result || !model.data.result || !waveform_.hasSelection() || model.data.grid.time.empty()) return {};
        const auto [from, to] = waveform_.selection();
        const auto bar = [&](double beat) {
            return plainBar(state_, model.data.result->grid.barAt(beat + 1e-3).number);
        };
        return std::pair{bar(from), bar(to - 0.01)};
    };
    panel_.lyrics().onChooseModel = [this] { chooseModel(); };
    panel_.lyrics().onExport = [this](LyricExport format, bool result) { exportLyrics(format, result); };
    paste_.onAccept = [this](const juce::String& text) {
        if (!controller_.pasteLyrics(text)) say(tx("No hay nada que colocar en ese texto."), colour::error);
        refresh();
    };

    button(beats_, "Ver pulsos", "Ver y corregir cada pulso (acércate para verlos)", [this] {
        const bool on = !waveform_.showBeats();
        preferences_.set("pulsos", on ? 1 : 0);
        waveform_.setShowBeats(on);
        refresh();
    });
    beats_.getProperties().set("check", true);
    waveform_.setShowBeats(preferences_.get("pulsos", 0) != 0);
    button(lower_, "Onda −", "Onda más baja (solo el dibujo; Alt + rueda)", [this] { waveform_.setGain(waveform_.gain() / 1.5f); });
    button(taller_, "Onda +", "Onda más alta (solo el dibujo; Alt + rueda)", [this] { waveform_.setGain(waveform_.gain() * 1.5f); });
    button(rewind_, "⏮", "Volver al principio", [this] { controller_.player().rewind(); });
    button(play_, "Reproducir", "Reproducir o pausar (barra espaciadora)", [this] { togglePlay(); });
    button(metronome_, "Metrónomo", "Activar o quitar el metrónomo (tecla M)", [this] {
        controller_.player().setMetronome(!controller_.player().metronome());
        refresh();
    });
    metronome_.getProperties().set("check", true);
    volume_.setTitle("Volumen");
    volume_.setTooltip("Volumen");
    volume_.setSliderStyle(juce::Slider::LinearHorizontal);
    volume_.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    volume_.setRange(0, 1, 0.01);
    volume_.setWantsKeyboardFocus(true);
    volume_.onValueChange = [this] { controller_.player().setVolume(static_cast<float>(volume_.getValue())); };
    addAndMakeVisible(volume_);
    grid_.setTitle("Rejilla");
    grid_.setTooltip(tx("Divisiones de la rejilla"));
    grid_.addItem(tx("Rejilla: compás"), static_cast<int>(GridKind::bar));
    grid_.addItem("Rejilla: 1/4", static_cast<int>(GridKind::quarter));
    grid_.addItem("Rejilla: 1/8", static_cast<int>(GridKind::eighth));
    grid_.addItem("Rejilla: 1/16", static_cast<int>(GridKind::sixteenth));
    grid_.addItem("Rejilla: tresillos", static_cast<int>(GridKind::triplet));
    gridKind_ = static_cast<GridKind>(juce::jlimit(1, 5, preferences_.get("rejilla", static_cast<int>(GridKind::quarter))));
    grid_.setSelectedId(static_cast<int>(gridKind_), juce::dontSendNotification);
    grid_.onChange = [this] {
        if (grid_.getSelectedId() > 0) setGridKind(static_cast<GridKind>(grid_.getSelectedId()));
    };
    waveform_.setGrid(gridKind_);
    addAndMakeVisible(grid_);
    button(magnet_, "Imán", "Imán: los marcadores se pegan al ataque más cercano", [this] {
        magnet_.setToggleState(!magnet_.getToggleState(), juce::dontSendNotification);
        waveform_.setMagnet(magnet_.getToggleState());
    });
    magnet_.getProperties().set("check", true);
    magnet_.setToggleState(true, juce::dontSendNotification);
    button(zoomOut_, "−", "Alejar", [this] { zoomTo(2.0, axis_.start + axis_.length / 2); });
    button(zoomIn_, "+", "Acercar", [this] {
        const double at = waveform_.model().toView(controller_.player().position());
        zoomTo(0.5, at >= axis_.start && at <= axis_.start + axis_.length ? at : axis_.start + axis_.length / 2);
    });
    button(zoomAll_, "Todo", "Ver la canción entera", [this] { showRange(0, axis_.duration); });
    button(fixed_, "Tempo fijo", "Toda la canción al BPM elegido", [this] { controller_.setRespectChanges(false); refresh(); });
    button(respect_, "Respetar cambios", "Conservar los frenazos y cambios de tempo, con números enteros",
           [this] { controller_.setRespectChanges(true); refresh(); });
    label(mode_, "", 11.5f, colour::dim);
    mode_.setJustificationType(juce::Justification::centred);
    countIn_.setTitle(tx("Entrada de conteo"));
    countIn_.setTooltip(tx("Compases de cuenta antes de la canción"));
    countIn_.addItem(tx("Sin entrada"), 1);
    countIn_.addItem(tx("Entrada: 1 compás"), 2);
    countIn_.addItem(tx("Entrada: 2 compases"), 3);
    countIn_.setSelectedId(3, juce::dontSendNotification);
    countIn_.onChange = [this] {
        if (countIn_.getSelectedId() > 0) controller_.setCountIn(countIn_.getSelectedId() - 1);
        refresh();
    };
    addAndMakeVisible(countIn_);
    button(complete_, "Completar compases", "Cortar o repetir audio para que todos los compases estén completos",
           [this] { controller_.setCompleteBars(!state_.settings.completeBars); refresh(); });
    button(countClicks_, "Clics en el archivo", "Incluir los clics de la cuenta en el archivo exportado",
           [this] { controller_.setCountClicks(!state_.settings.countClicks); refresh(); });
    button(acceptAll_, "Aceptar todas las propuestas", "Aceptar de una vez todos los arreglos propuestos (se puede deshacer)",
           [this] { controller_.acceptAllBars(); refresh(); });
    label(metreInfo_, "", 12.0f, colour::dim);
    button(curve_, "Curva de tempo", "Ver siempre la curva del tempo", [this] {
        preferences_.set("curva", preferences_.get("curva", 0) != 0 ? 0 : 1);
        refresh();
    });
    for (auto* b : {&complete_, &countClicks_, &curve_}) b->getProperties().set("check", true);
    button(cancel_, "Cancelar", "Cancelar el trabajo en curso", [this] { controller_.cancel(); });
    label(message_, "", 13.0f, colour::dim);
    addChildComponent(progressBar_);
    progressBar_.setTitle("Progreso");

    label(bpmLabel_, "BPM destino", 13.0f, colour::dim);
    bpmLabel_.setJustificationType(juce::Justification::centred);
    bpm_.setTitle("BPM destino");
    bpm_.setFont(uiFont(46.0f, true));
    bpm_.setJustification(juce::Justification::centred);
    bpm_.setInputRestrictions(8, "0123456789.,");
    bpm_.setSelectAllWhenFocused(true);
    bpm_.setIndents(0, 0);
    bpm_.onReturnKey = [this] { commitBpm(); };
    bpm_.onFocusLost = [this] { commitBpm(); };
    addAndMakeVisible(bpm_);
    label(detected_, "", 12.0f, colour::dim);
    detected_.setJustificationType(juce::Justification::centred);
    const auto typed = [this] { return bpm_.getText().replaceCharacter(',', '.').getDoubleValue(); };
    // Sin decimales salvo que los escriba la persona.
    const auto scaled = [this, typed](double factor) {
        const double now = typed(), value = now * factor;
        setBpm(std::abs(now - std::round(now)) < 1e-6 ? std::round(value) : value);
    };
    button(half_, "÷2", "La mitad del tempo", [scaled] { scaled(0.5); });
    button(twice_, "×2", "El doble del tempo", [scaled] { scaled(2); });
    button(suggested_, "Sugerido", "Usar el número entero más cercano al tempo detectado", [this] {
        if (state_.analysis) setBpm(Controller::suggestedBpm(*state_.analysis));
    });
    button(project_, "Usar tempo del proyecto", "Usar el tempo del proyecto del DAW", [this] {
        setBpm(processor_.hostBpm() / state_.metre.quartersPerBeat); // el DAW cuenta en negras
    });
    project_.setVisible(false); // solo dentro de un DAW que informe su tempo
    label(unit_, "", 11.5f, colour::dim);
    unit_.setJustificationType(juce::Justification::centred);
    label(barLabel_, "Compás", 13.0f, colour::text);
    bar_.setTitle(tx("Pulsos por compás"));
    bar_.addItem(tx("Automático"), 1);
    bar_.addItem(tx("4/4 · marcha/balada"), 2);
    bar_.addItem(tx("3/4 · vals"), 3);
    bar_.addItem("2/4", 4);
    bar_.addItem("6/8", 5);
    bar_.onChange = [this] {
        const int id = bar_.getSelectedId();
        const pipo::Metre chosen[] = {pipo::Metre::none, pipo::Metre::fourFour, pipo::Metre::threeFour,
                                      pipo::Metre::twoFour, pipo::Metre::sixEight};
        if (id > 0) controller_.setMetre(static_cast<int>(chosen[id - 1]));
    };
    addAndMakeVisible(bar_);
    label(oneLabel_, "Mover el tiempo 1", 13.0f, colour::text);
    button(downEarlier_, "◀", "El primer tiempo del compás está un pulso antes", [this] { controller_.shiftDownbeat(-1); });
    button(downLater_, "▶", "El primer tiempo del compás está un pulso después", [this] { controller_.shiftDownbeat(1); });
    button(process_, "Procesar", "Ajustar la canción al tempo elegido", [this] {
        if (!state_.analysis) {
            controller_.analyse();
            return;
        }
        commitBpm();
        controller_.process();
    });
    process_.getProperties().set("primary", true);
    button(addStems_, "Añadir pistas…", "Añadir otras pistas de la misma canción (voz, bajo…)", [this] { chooseStems(); });
    button(clearStems_, "Quitar", "Quitar las pistas añadidas", [this] { controller_.clearStems(); });
    label(stemsInfo_, "", 12.0f, colour::dim);
    stemsInfo_.setJustificationType(juce::Justification::topLeft);
    drag_.onDragStarted = [this] { controller_.markDragged(); };
    addAndMakeVisible(drag_);
    button(save_, "Guardar como…", "Guardar el resultado en un archivo", [this] { chooseExport(); });
    format_.setTitle("Formato del archivo");
    format_.addItem("WAV 24 bits", 1);
    format_.addItem("WAV 32 bits float", 2);
    format_.onChange = [this] { controller_.setFloat32(format_.getSelectedId() == 2); };
    addAndMakeVisible(format_);
    label(map_, "", 12.0f, colour::text);
    map_.setJustificationType(juce::Justification::topLeft);
    map_.setTitle("Mapa de tempo");
    map_.setMinimumHorizontalScale(1.0f);
    map_.setVisible(false);
    button(saveMap_, "Guardar mapa de tempo…", "Guardar el mapa de tempo (MIDI y texto) para el DAW", [this] { chooseMap(); });
    saveMap_.setVisible(false);
    // Los ajustes que casi nunca hacen falta van plegados al final de "Revisar".
    for (juce::Component* c : std::initializer_list<juce::Component*>{&barLabel_, &bar_, &oneLabel_, &downEarlier_, &downLater_, &grid_,
                                                                       &magnet_, &complete_, &countClicks_, &curve_, &tapHere_,
                                                                       &restore_, &acceptAll_, &metreInfo_})
        advanced_.addAndMakeVisible(c);
    advanced_.onResized = [this] { layoutAdvanced(); };
    panel_.review().setAdvanced(advanced_, [this](int width) { return advancedHeight(width); });

    divider_.onStart = [this] { dividerFrom_ = panel_.getHeight(); };
    divider_.onDrag = [this](int dy) {
        preferences_.set("panelAlto", juce::jmax(1, dividerFrom_ - dy));
        resized();
    };
    addChildComponent(divider_);
    addChildComponent(barStrip_);
    barStrip_.onClose = [this] { waveform_.clearBars(); };
    barStrip_.onListen = [this] {
        const auto chosen = waveform_.barSelection();
        if (!chosen) return;
        const auto from = barSourceTime(state_, chosen->first), to = barSourceTime(state_, chosen->second);
        if (from && to) listen("compas", juce::jmax(0.0, *from), juce::jmin(*to, state_.song->audio->duration()));
    };
    barStrip_.onAlign = [this] { alignSelection(); };
    barStrip_.onTempo = [this] { editSelectionTempo(); };
    barStrip_.onSection = [this] {
        if (const auto chosen = waveform_.barSelection()) {
            controller_.makeSection(chosen->first, chosen->second);
            refresh();
            hint(tx("Sección creada: arrastra sus bordes en la línea de tempo."));
        }
    };
    barStrip_.onApplyTempo = [this](int bpm, int sign) { applySelectionTempo(bpm, sign); };
    barStrip_.onMoved = [this] {
        if (barStrip_.getHeight() == (barStrip_.editing() ? SelectionStrip::kEditHeight : SelectionStrip::kHeight))
            remember(barStrip_, "tira");
    };
    taps_.onMoved = [this] { remember(taps_, "tarjeta"); };
    addChildComponent(taps_);
    taps_.onTap = [this] { tap(); };
    taps_.onFinish = [this] { finishTapping(); };
    taps_.onApply = [this] { applyTapping(); };
    taps_.onCancel = [this] { cancelTapping(); };
    addChildComponent(paste_); // encima de todo
    addChildComponent(guide_);
    guide_.onClose = [this] { showGuide(false); };

    setWantsKeyboardFocus(true);
    setResizable(true, true);
    setResizeLimits(1000, 640, 2400, 1500);
    int width = 1200, height = 760; // lo que quepa en la pantalla
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) {
        width = juce::jlimit(1000, 1200, juce::roundToInt(display->userBounds.getWidth()) - 20);
        height = juce::jlimit(640, 760, juce::roundToInt(display->userBounds.getHeight()) - 60);
    }
    setSize(width, height);
    guide_.setVisible(preferences_.get("guia", 0) == 0);
    applyTheme();
    startTimerHz(30);
}

PluginEditor::~PluginEditor() {
    stopTimer();
    chooser_.reset();
    scroll_.removeListener(this);
    bpm_.onFocusLost = nullptr; // el campo no debe tocar un editor a medio destruir
    tooltips_.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

// --- Acciones ---

void PluginEditor::say(const juce::String& text, juce::Colour tint) {
    message_.setColour(juce::Label::textColourId, tint);
    message_.setText(text, juce::dontSendNotification);
    message_.setTooltip(text);
}

void PluginEditor::setBpm(double bpm) {
    if (!state_.song) return;
    if (controller_.setTargetBpm(bpm)) bpm_.setText(bpmText(bpm), false);
    refresh();
    if (!(bpm >= 40 && bpm <= 240)) say(tx("El BPM debe estar entre 40 y 240."), colour::error);
}

void PluginEditor::commitBpm() {
    const auto text = bpm_.getText().replaceCharacter(',', '.');
    if (!state_.song || text.isEmpty()) return;
    const double value = text.getDoubleValue(), current = controller_.snapshot().settings.targetBpm;
    if (std::abs(value - current) < 1.0e-9) return;
    // El sugerido que solo se muestra no cambia nada hasta que se escribe otro.
    if (current <= 0 && state_.analysis && value == Controller::suggestedBpm(*state_.analysis)) return;
    setBpm(value);
}

void PluginEditor::clip(ClipOp::Type type, double gainDb) {
    if (!waveform_.hasSelection() || !state_.result) return;
    const auto [from, to] = waveform_.selection();
    ClipOp op{type, from, to, gainDb};
    if (controller_.addClip(op) && (type == ClipOp::Type::remove || type == ClipOp::Type::trim)) waveform_.select(0, 0);
    refresh();
}

// --- Tema ---

void PluginEditor::setTheme(ThemeChoice choice) {
    preferences_.setTheme(choice);
    applyTheme();
}

void PluginEditor::applyTheme() {
    const auto choice = preferences_.theme();
    const bool dark = choice == ThemeChoice::dark ||
                      (choice == ThemeChoice::system && juce::Desktop::getInstance().isDarkModeActive());
    colour::use(dark);
    themeShown_ = dark ? 1 : 0;
    theme_.apply();
    for (juce::Component* parent : std::initializer_list<juce::Component*>{this, &advanced_})
        for (auto* child : parent->getChildren())
            if (auto* l = dynamic_cast<juce::Label*>(child))
                if (l->getProperties().contains("tono"))
                    l->setColour(juce::Label::textColourId, static_cast<int>(l->getProperties()["tono"]) == 1 ? colour::dim : colour::text);
    waveform_.clearBars();
    backdrop_ = {};
    sendLookAndFeelChange();
    bpm_.applyColourToAllText(colour::text);
    refresh();
    repaint();
}

void PluginEditor::showMenu() {
    juce::PopupMenu menu, themes;
    const juce::Component::SafePointer<PluginEditor> safe(this);
    const std::pair<ThemeChoice, const char*> items[] = {
        {ThemeChoice::system, "Sistema"}, {ThemeChoice::light, "Claro"}, {ThemeChoice::dark, "Oscuro"}};
    for (const auto& [value, name] : items)
        themes.addItem(name, true, preferences_.theme() == value, [safe, value = value] {
            if (safe != nullptr) safe->setTheme(value);
        });
    menu.addSubMenu("Tema", themes);
    if (processor_.showAudioSettings)
        menu.addItem(tx("Salida de audio…"), [safe] {
            if (safe != nullptr && safe->processor_.showAudioSettings) safe->processor_.showAudioSettings();
        });
    menu.addSeparator();
    menu.addItem(tx("Restaurar todo"), restore_.isEnabled(), false, [safe] {
        if (safe != nullptr) safe->restore_.triggerClick();
    });
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(menu_).withParentComponent(this));
}

void PluginEditor::hint(const juce::String& text) {
    hint_ = text;
    hintTicks_ = 30 * 8;
}

void PluginEditor::undo(bool redo) {
    refresh();
    const auto name = redo ? state_.redoName : state_.undoName;
    if (redo ? !state_.canRedo : !state_.canUndo) return;
    if (redo) controller_.redo();
    else controller_.undo();
    hint(tx(redo ? "Rehecho: " : "Deshecho: ") + name + ".");
    refresh();
}

// --- Escuchar ---

void PluginEditor::listen(const juce::String& key, double from, double to) {
    if (!state_.song) return;
    const bool same = listen_.on && listen_.key == key;
    stopListening();
    if (same) return;
    auto& player = controller_.player();
    const auto [start, end] = listenRange(state_, from, to);
    listen_ = {true, player.metronome(), key, start, end};
    const auto& model = waveform_.model();
    const double first = model.toView(start), last = model.toView(end), pad = juce::jmax(0.5, (last - first) * 0.08);
    showRange(first - pad, last - first + 2 * pad);
    double until = to;
    for (std::size_t i = 0; i + 1 < state_.barLines.size(); ++i) // un sitio sin ancho: su compas
        if (to - from < 0.3 && state_.barLines[i].time <= from + 0.05 && state_.barLines[i + 1].time > from + 0.05)
            until = state_.barLines[i + 1].time;
    waveform_.setHighlight(model.toView(from), juce::jmax(model.toView(until), model.toView(from) + 0.2));
    player.setMetronome(true);
    player.seek(start);
    player.setPlaying(true);
    stalled_ = 0;
    panel_.review().setListening(key);
    barStrip_.setListening(key == "compas");
    refresh();
}

void PluginEditor::stopListening() {
    if (!listen_.on) return;
    listen_.on = false;
    auto& player = controller_.player();
    player.setPlaying(false);
    player.setMetronome(listen_.metronome);
    waveform_.setHighlight(0, 0);
    panel_.review().setListening({});
    barStrip_.setListening(false);
    refresh();
}

void PluginEditor::tickListening() {
    if (!listen_.on) return;
    const auto& player = controller_.player();
    if (!player.isPlaying() || player.position() >= listen_.end - 0.01) stopListening();
}

// --- Actualizar solo ---

bool PluginEditor::autoUpdate(std::uint32_t now) {
    if (!outdated_ || tapping_ || waveform_.draggingBar() || state_.busy != JobKind::none || !state_.beats) return false;
    if (now - changedAt_ < kUpdatePause) return false;
    outdated_ = false;
    controller_.process(true);
    refresh();
    return true;
}

// --- Compases elegidos ---

double PluginEditor::pullBeats() const {
    const double quarters = state_.beats ? state_.metre.quartersPerBeat : 1.0;
    const int id = pullUnit_.getSelectedId();
    if (id == 1) return 1000; // todo el compas
    if (id == 3) return quarters > 1.25 ? 1.0 / 3 : 0.5;
    return 1.0;
}

std::optional<double> PluginEditor::selectedSection() const {
    const auto chosen = waveform_.barSelection();
    if (!chosen) return {};
    for (const auto& b : waveform_.blocks())
        if (b.from == chosen->first && (b.to == chosen->second || (b.to > chosen->second && chosen->second > waveform_.lastBar())))
            return b.id;
    return {};
}

void PluginEditor::updateBarStrip() {
    const auto chosen = waveform_.barSelection();
    if (!chosen || tapping_) {
        if (barStrip_.isVisible()) {
            barStrip_.setVisible(false);
            barStrip_.stopEditing();
            barStrip_.setVisible(false);
            if (listen_.on && listen_.key == "compas") stopListening();
        }
        return;
    }
    const long long first = shownBar(state_, chosen->first), last = shownBar(state_, chosen->second - 1);
    const auto title = last > first ? tx("Compases ") + juce::String(first) + " a " + juce::String(last)
                                    : tx("Compás ") + juce::String(first);
    barStrip_.open(title, viewResult_shown_);
    barStrip_.setListening(listen_.on && listen_.key == "compas");
    placeFloating(barStrip_, "tira", stripPlace());
}

// Abajo de la onda sin tapar lo elegido; si no cabe, sobre las filas de debajo.
juce::Point<int> PluginEditor::stripPlace() const {
    const auto wave = waveform_.getBounds();
    const auto box = waveform_.barSelectionBox();
    const int width = barStrip_.getWidth(), height = barStrip_.getHeight();
    const int left = wave.getX() + juce::roundToInt(box.getX()), right = wave.getX() + juce::roundToInt(box.getRight());
    const int y = wave.getBottom() - height - 6;
    const int middle = wave.getCentreX() - width / 2;
    if (middle + width <= left - 6 || middle >= right + 6) return {middle, y};
    if (right + 6 + width <= wave.getRight()) return {right + 6, y};
    if (left - 6 - width >= wave.getX()) return {left - 6 - width, y};
    return {middle, wave.getBottom() + 2};
}

// Donde la persona la dejo (en milesimas de la ventana) o, si no, donde toca.
void PluginEditor::placeFloating(Floating& card, const char* key, juce::Point<int> fallback) {
    const int x = preferences_.get((std::string(key) + "X").c_str(), -1), y = preferences_.get((std::string(key) + "Y").c_str(), -1);
    card.moveInside(x >= 0 && y >= 0 ? juce::Point<int>(x * getWidth() / 1000, y * getHeight() / 1000) : fallback);
}

void PluginEditor::remember(const Floating& card, const char* key) {
    preferences_.set((std::string(key) + "X").c_str(), card.getX() * 1000 / juce::jmax(1, getWidth()));
    preferences_.set((std::string(key) + "Y").c_str(), card.getY() * 1000 / juce::jmax(1, getHeight()));
}

void PluginEditor::report(const PullOutcome& outcome, bool selection) {
    using R = PullOutcome::Result;
    const auto ms = juce::String(juce::roundToInt(outcome.largestMs));
    const auto percent = juce::String(juce::roundToInt(outcome.stretch * 100));
    juce::String text;
    switch (outcome.result) {
        case R::done:
            text = outcome.count == 1 ? tx("Se ajustó 1 golpe: ") + ms + " ms."
                                      : tx("Se ajustaron ") + juce::String(outcome.count) + tx(" golpes, el mayor ") + ms + " ms.";
            if (outcome.stretch > kPullWarn) text << tx(" Se estira un ") << percent << tx(" %: escúchalo.");
            break;
        case R::already:
            text = tx(selection ? "Nada que ajustar: los golpes claros ya están en la rejilla." : "Ese golpe ya está en la rejilla.");
            break;
        case R::noHit:
            text = selection ? tx("No se cambia nada: no hay golpes claros que estén fuera (de ") +
                                   juce::String(juce::roundToInt(outcome.leastMs)) + tx(" a 100 ms).")
                             : tx("Aquí no hay un golpe claro: no se cambia nada.");
            break;
        case R::tooMuch: text = tx("Habría que estirar demasiado (") + percent + tx(" %): no se cambia nada."); break;
        case R::unavailable: text = tx("Primero pulsa Procesar."); break;
    }
    hint(text);
}

void PluginEditor::pull(double hit, double view, bool snapped) {
    const auto outcome = controller_.pullHit(hit, view, pullBeats(), snapped);
    if (outcome.result == PullOutcome::Result::done) {
        juce::String text = tx("Golpe jalado.");
        if (outcome.stretch > kPullWarn)
            text << tx(" Se estira un ") << juce::roundToInt(outcome.stretch * 100) << tx(" %: escúchalo.");
        hint(text);
    } else {
        report(outcome, false);
    }
    refresh();
}

void PluginEditor::alignSelection() {
    const auto chosen = waveform_.barSelection();
    if (!chosen || !viewResult_shown_) return;
    report(controller_.alignBars(waveform_.barView(chosen->first), waveform_.barView(chosen->second), pullBeats()), true);
    refresh();
}

void PluginEditor::editSelectionTempo() {
    const auto chosen = waveform_.barSelection();
    if (!chosen) return;
    int bpm = state_.settings.respectChanges ? tempoOfBars(state_, chosen->first, chosen->second) : 0;
    int sign = 0;
    if (const auto id = selectedSection())
        for (const auto& e : state_.sections)
            if (!e.metre && std::abs(e.id - *id) < 1.0e-6) bpm = e.bpm, sign = e.sign;
    if (bpm <= 0) bpm = juce::roundToInt(chosenBpm(state_));
    updateBarStrip();
    barStrip_.editTempo(bpm, sign);
    placeFloating(barStrip_, "tira", stripPlace());
    if (isShowing()) barStrip_.bpm.grabKeyboardFocus();
}

void PluginEditor::applySelectionTempo(int bpm, int sign) {
    const auto chosen = waveform_.barSelection();
    if (!chosen) return;
    const long long to = chosen->second > waveform_.lastBar() ? 0 : chosen->second;
    if (!controller_.setMarker(selectedSection().value_or(-1), chosen->first, to, bpm, sign)) {
        hint(tx("Escribe un tempo entero entre 40 y 240."));
        return;
    }
    barStrip_.stopEditing();
    waveform_.clearBars();
    refresh();
}

void PluginEditor::addMarkerAt(long long bar) {
    if (!state_.beats) return;
    long long to = waveform_.lastBar() + 1, from = bar;
    for (const auto& b : waveform_.blocks()) {
        if (bar >= b.from && bar < b.to) from = b.from, to = b.to;
    }
    if (from == bar)
        for (const auto& b : waveform_.blocks())
            if (b.from > bar) to = juce::jmin(to, b.from);
    waveform_.selectBars(from, to - 1);
    editSelectionTempo();
}

void PluginEditor::goTo(const juce::String& text) {
    const auto time = positionTime(state_, text);
    if (!time || !state_.song) return hint(tx("Escribe compás.tiempo, por ejemplo 87.3."));
    const double at = juce::jlimit(0.0, state_.song->audio->duration(), *time);
    controller_.player().seek(at);
    const double view = waveform_.model().toView(at);
    if (view < axis_.start || view > axis_.start + axis_.length || axis_.length > 30) showRange(view - 6, 12);
    waveform_.setPlayhead(view);
    position_.setText(positionText(state_, at), juce::dontSendNotification);
}

// --- Menus contextuales ---

void PluginEditor::showContext(juce::Point<float> at) {
    const auto entries = waveform_.menuFor(at);
    if (entries.empty()) return;
    const auto target = waveform_.targetAt(at);
    const juce::Component::SafePointer<PluginEditor> safe(this);
    juce::PopupMenu menu, sub;
    juce::String group;
    const auto flush = [&] {
        if (group.isNotEmpty()) menu.addSubMenu(group, sub);
        sub.clear();
        group.clear();
    };
    for (const auto& entry : entries) {
        if (entry.group != group) flush(), group = entry.group;
        (group.isEmpty() ? menu : sub).addItem(entry.text, entry.enabled, false, [safe, act = entry.act, target] {
            if (safe != nullptr) safe->runMenu(act, target);
        });
    }
    flush();
    const auto screen = waveform_.localPointToGlobal(at.roundToInt());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({screen.x, screen.y, 1, 1}).withParentComponent(this));
}

void PluginEditor::runMenu(MenuAct act, const WaveformView::Target& t) {
    const auto source = waveform_.model().toSource(t.time);
    // Un menu sobre un compas fuera de lo elegido lo elige primero.
    const auto takeBar = [&] {
        const auto chosen = waveform_.barSelection();
        if (!chosen || t.bar < chosen->first || t.bar >= chosen->second) waveform_.selectBars(t.bar, t.bar);
    };
    const auto takeSection = [&] {
        for (const auto& b : waveform_.blocks())
            if (std::abs(b.id - t.section) < 1.0e-6) waveform_.selectBars(b.from, b.to - 1);
    };
    const auto metre = [&](pipo::Metre sign) {
        takeBar();
        const auto chosen = waveform_.barSelection();
        if (!chosen) return;
        int bpm = state_.settings.respectChanges ? tempoOfBars(state_, chosen->first, chosen->second) : 0;
        if (bpm <= 0) bpm = juce::roundToInt(chosenBpm(state_));
        applySelectionTempo(bpm, static_cast<int>(sign));
    };
    switch (act) {
        case MenuAct::alignBeat: report(controller_.alignAt(t.time, pullBeats()), false); break;
        case MenuAct::listenHere: listen("aqui " + juce::String(source, 2), source, source); break;
        case MenuAct::release: controller_.releasePull(t.hit); break;
        case MenuAct::thisIsOne:
            if (const int shift = waveform_.oneShift(t.time); shift != 0)
                controller_.shiftBar(waveform_.lineBefore(t.time), shift, true);
            break;
        case MenuAct::listen:
            takeBar();
            if (barStrip_.onListen) barStrip_.onListen();
            break;
        case MenuAct::align:
            takeBar();
            alignSelection();
            break;
        case MenuAct::tempo:
            takeBar();
            editSelectionTempo();
            break;
        case MenuAct::metre44: metre(pipo::Metre::fourFour); break;
        case MenuAct::metre34: metre(pipo::Metre::threeFour); break;
        case MenuAct::metre24: metre(pipo::Metre::twoFour); break;
        case MenuAct::metre68: metre(pipo::Metre::sixEight); break;
        case MenuAct::makeSection:
            takeBar();
            if (barStrip_.onSection) barStrip_.onSection();
            break;
        case MenuAct::releaseBar:
            if (t.line >= 0 && t.line < static_cast<int>(state_.barLines.size()))
                controller_.releaseBar(state_.barLines[static_cast<std::size_t>(t.line)].time);
            break;
        case MenuAct::listenSection:
            takeSection();
            if (barStrip_.onListen) barStrip_.onListen();
            break;
        case MenuAct::tempoSection:
            takeSection();
            editSelectionTempo();
            break;
        case MenuAct::respect: controller_.setSectionMode(t.section, 1); break;
        case MenuAct::straighten: controller_.setSectionMode(t.section, 0); break;
        case MenuAct::steps: controller_.setSectionMode(t.section, 2); break;
        case MenuAct::removeSection: controller_.removeSection(t.section); break;
    }
    refresh();
}

// --- Marcar el 1 a mano ---

void PluginEditor::startTapping(double from) {
    if (!state_.song || !state_.beats) return;
    stopListening();
    waveform_.clearBars();
    setViewResult(false);
    auto& player = controller_.player();
    tapping_ = true;
    tapped_.clear();
    tapMetronome_ = player.metronome();
    player.setMetronome(false);
    double start = juce::jmax(0.0, from);
    if (!state_.barLines.empty() && start > 0) start = listenRange(state_, start, start).first;
    player.seek(start);
    player.setPlaying(true);
    stalled_ = 0;
    showRange(start - 1, 20);
    waveform_.setProposal({});
    taps_.showTapping(0);
    taps_.setVisible(true);
    resized();
    if (isShowing()) grabKeyboardFocus();
}

void PluginEditor::tap() { tapAt(controller_.player().position()); }

void PluginEditor::tapAt(double sourceTime) {
    if (!tapping_ || taps_.confirming()) return;
    if (!tapped_.empty() && std::abs(sourceTime - tapped_.back()) < 0.25) return; // rebote
    tapped_.push_back(sourceTime);
    taps_.showTapping(static_cast<int>(tapped_.size()));
}

void PluginEditor::finishTapping() {
    if (!tapping_) return;
    controller_.player().setPlaying(false);
    fit_ = controller_.fitTaps(tapped_);
    if (static_cast<int>(tapped_.size()) < kMinTaps || fit_.bars.size() < 2) {
        taps_.showConfirm(tx("Con tan pocas marcas no se puede. Pulsa en al menos 3 «1» seguidos."));
        taps_.apply.setVisible(false);
        return;
    }
    waveform_.setProposal(fit_.bars);
    const double from = fit_.bars.front(), to = fit_.bars.back();
    showRange(from - 2, to - from + 4);
    auto text = juce::String(static_cast<int>(fit_.bars.size()) - 1) + tx(fit_.bars.size() == 2 ? " compás" : " compases") +
                tx(" (líneas de puntos). ¿Se usan?");
    if (fit_.rejected > 0)
        text << " " << tx("No cuentan ") << fit_.rejected << tx(fit_.rejected == 1 ? " marca suelta." : " marcas sueltas.");
    taps_.showConfirm(text);
}

void PluginEditor::applyTapping() {
    if (!tapping_ || fit_.bars.size() < 2) return;
    const auto bars = fit_.bars;
    cancelTapping();
    controller_.applyTaps(bars);
    refresh();
}

void PluginEditor::cancelTapping() {
    if (!tapping_) return;
    tapping_ = false;
    tapped_.clear();
    fit_ = {};
    auto& player = controller_.player();
    player.setPlaying(false);
    player.setMetronome(tapMetronome_);
    waveform_.setProposal({});
    taps_.setVisible(false);
    refresh();
}

void PluginEditor::showGuide(bool show) {
    if (!show) preferences_.set("guia", 1);
    guide_.setVisible(show);
    if (show) {
        guide_.setBounds(getLocalBounds());
        guide_.toFront(false);
        if (isShowing()) guide_.ok.grabKeyboardFocus();
    }
}

void PluginEditor::exportText(bool midi) {
    if (!state_.analysis) return;
    const auto base = state_.songFile.getParentDirectory().getChildFile(
        state_.songFile.getFileNameWithoutExtension() + (midi ? " - acordes.mid" : " - acordes.txt"));
    chooser_ = std::make_unique<juce::FileChooser>(midi ? tx("Guardar tempo y acordes (MIDI)") : tx("Guardar la hoja de acordes"),
                                                   base, midi ? "*.mid" : "*.txt");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe = juce::Component::SafePointer<PluginEditor>(this), midi](const juce::FileChooser& c) {
                              const auto file = c.getResult();
                              if (safe == nullptr || file == juce::File() || file == safe->state_.songFile) return;
                              const bool latin = safe->preferences_.get("latino", 1) != 0;
                              const auto snapshot = safe->controller_.snapshot();
                              const bool ok = midi ? writeMidi(snapshot, latin, file)
                                                   : file.replaceWithText(chordSheet(snapshot, latin), false, false, "\n");
                              safe->say(ok ? tx("Guardado: ") + file.getFileName() : tx("⚠ No se pudo guardar el archivo."),
                                        ok ? colour::text : colour::error);
                          });
}

void PluginEditor::chooseModel() {
    chooser_ = std::make_unique<juce::FileChooser>(tx("Elegir el archivo de la IA de letra"),
                                                   juce::File::getSpecialLocation(juce::File::userHomeDirectory), "*.bin");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<PluginEditor>(this)](const juce::FileChooser& c) {
                              if (safe != nullptr && c.getResult() != juce::File())
                                  safe->controller_.useLyricsModelFile(c.getResult());
                          });
}

void PluginEditor::exportLyrics(LyricExport format, bool result) {
    if (!state_.lyrics) return;
    const bool timed = format != LyricExport::txt;
    juce::String name = state_.songFile.getFileNameWithoutExtension();
    name << (format == LyricExport::chords ? " - letra y acordes" : " - letra");
    if (timed && result && state_.result) name << " - " << bpmText(state_.result->plan.targetBpm) << " BPM";
    else if (timed) name << " (tiempos del original)";
    const char* extension = format == LyricExport::lrc ? "lrc" : format == LyricExport::srt ? "srt" : "txt";
    chooser_ = std::make_unique<juce::FileChooser>(tx("Guardar la letra"),
                                                   state_.songFile.getParentDirectory().getChildFile(name + "." + extension),
                                                   juce::String("*.") + extension);
    chooser_->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
            juce::FileBrowserComponent::warnAboutOverwriting,
        [safe = juce::Component::SafePointer<PluginEditor>(this), format, result](const juce::FileChooser& c) {
            const auto file = c.getResult();
            if (safe == nullptr || file == juce::File() || file == safe->state_.songFile) return;
            const auto snapshot = safe->controller_.snapshot();
            const bool latin = safe->preferences_.get("latino", 1) != 0, simple = safe->preferences_.get("simples", 0) != 0;
            const auto text = lyricsExport(snapshot, format, result, latin, simple);
            const bool ok = text.isNotEmpty() && file.replaceWithText(text, false, false, "\n");
            const int left = format == LyricExport::lrc || format == LyricExport::srt ? untimedLines(*snapshot.lyrics) : 0;
            auto message = ok ? tx("Guardado: ") + file.getFileName() : tx("⚠ No se pudo guardar el archivo.");
            if (ok && left > 0) message << " (" << left << tx(left == 1 ? " línea sin hora no se incluyó)" : " líneas sin hora no se incluyeron)");
            safe->say(message, ok ? colour::text : colour::error);
        });
}

void PluginEditor::chooseSong() {
    chooser_ = std::make_unique<juce::FileChooser>(tx("Abrir canción"), state_.songFile.getParentDirectory(),
                                                   "*.wav;*.aif;*.aiff;*.mp3;*.flac");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<PluginEditor>(this)](const juce::FileChooser& c) {
                              if (safe != nullptr && c.getResult() != juce::File()) safe->controller_.loadSong(c.getResult());
                          });
}

void PluginEditor::chooseStems() {
    chooser_ = std::make_unique<juce::FileChooser>(tx("Añadir pistas de la misma canción"),
                                                   state_.songFile.getParentDirectory(), "*.wav;*.aif;*.aiff;*.mp3;*.flac");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe = juce::Component::SafePointer<PluginEditor>(this)](const juce::FileChooser& c) {
                              if (safe != nullptr) safe->controller_.addStems(c.getResults());
                          });
}

void PluginEditor::chooseExport() {
    if (!state_.result) return;
    const bool single = state_.result->files.size() == 1;
    const auto folder = state_.songFile.getParentDirectory();
    chooser_ = std::make_unique<juce::FileChooser>(
        single ? tx("Guardar el resultado") : tx("Elegir la carpeta para las pistas"),
        single ? folder.getChildFile(state_.result->files[0].getFileName()) : folder, single ? "*.wav" : "");
    const int flags = single ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                                   juce::FileBrowserComponent::warnAboutOverwriting
                             : juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories;
    chooser_->launchAsync(flags, [safe = juce::Component::SafePointer<PluginEditor>(this), single](const juce::FileChooser& c) {
        auto file = c.getResult();
        if (safe == nullptr || file == juce::File()) return;
        if (single && !file.hasFileExtension("wav")) file = file.withFileExtension("wav");
        safe->controller_.exportTo(file);
    });
}

void PluginEditor::chooseMap() {
    if (!state_.result) return;
    const auto name = state_.songFile.getFileNameWithoutExtension() + tx(" - mapa de tempo.mid");
    chooser_ = std::make_unique<juce::FileChooser>(tx("Guardar el mapa de tempo"),
                                                   state_.songFile.getParentDirectory().getChildFile(name), "*.mid");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe = juce::Component::SafePointer<PluginEditor>(this)](const juce::FileChooser& c) {
                              auto file = c.getResult();
                              if (safe == nullptr || file == juce::File()) return;
                              file = file.withFileExtension("mid");
                              const auto state = safe->controller_.snapshot();
                              writeMidi(state, true, file);
                              file.withFileExtension("txt").replaceWithText(tempoMapText(state), false, false, "\n");
                          });
}

void PluginEditor::togglePlay() {
    auto& player = controller_.player();
    player.setPlaying(!player.isPlaying());
    stalled_ = 0;
    refresh();
}

void PluginEditor::setViewResult(bool result) {
    if (result && !state_.result) return;
    controller_.player().setUseResult(result);
    refresh();
}

void PluginEditor::setGridKind(GridKind kind) {
    gridKind_ = kind;
    preferences_.set("rejilla", static_cast<int>(kind));
    grid_.setSelectedId(static_cast<int>(kind), juce::dontSendNotification);
    waveform_.setGrid(kind);
}

bool PluginEditor::keyPressed(const juce::KeyPress& key) {
    const bool escape = key.isKeyCode(juce::KeyPress::escapeKey);
    if (guide_.isVisible() && (escape || key.isKeyCode(juce::KeyPress::returnKey))) {
        showGuide(false);
        return true;
    }
    if (!state_.song) return false;
    if (escape && tapping_) {
        cancelTapping();
        return true;
    }
    if (escape && waveform_.barSelection()) {
        waveform_.clearBars();
        return true;
    }
    const auto mods = key.getModifiers();
    if ((mods.isCommandDown() || mods.isCtrlDown()) && (key.getKeyCode() == 'z' || key.getKeyCode() == 'Z')) {
        undo(mods.isShiftDown());
        return true;
    }
    if (key.isKeyCode(juce::KeyPress::spaceKey)) {
        togglePlay();
        return true;
    }
    if (mods.isAnyModifierKeyDown()) return false;
    const auto c = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());
    if (c == 't' && tapping_) { // solo mientras se marca; si no, la tecla es del DAW
        tap();
        return true;
    }
    if (c == 'a') {
        setViewResult(!viewResult_shown_);
        return true;
    }
    if (c == 'm') {
        metronome_.triggerClick();
        return true;
    }
    return false;
}

// --- Arrastrar archivos dentro ---

bool PluginEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& path : files)
        if (Controller::isAudioFile(juce::File(path)) && !juce::File(path).isAChildOf(controller_.rendersFolder()))
            return true;
    return false;
}

void PluginEditor::fileDragEnter(const juce::StringArray&, int, int) {
    dropHover_ = true;
    repaint();
}

void PluginEditor::fileDragExit(const juce::StringArray&) {
    dropHover_ = false;
    repaint();
}

void PluginEditor::filesDropped(const juce::StringArray& paths, int x, int y) {
    dropHover_ = false;
    repaint();
    juce::Array<juce::File> files;
    for (const auto& path : paths) {
        const juce::File f(path);
        if (Controller::isAudioFile(f) && !f.isAChildOf(controller_.rendersFolder())) files.add(f);
    }
    if (files.isEmpty()) return;
    // Sobre la zona de pistas se anaden como pistas; en el resto, es la cancion.
    if (state_.song && stemsArea_.contains(x, y)) controller_.addStems(files);
    else controller_.loadSong(files[0]);
    refresh();
}

// --- Vista ---

void PluginEditor::scrollBarMoved(juce::ScrollBar*, double start) {
    zoomTargetLength_ = 0;
    axis_.set(start, axis_.length);
    waveform_.axisChanged();
    tempo_.repaint();
}

void PluginEditor::axisChanged() {
    scroll_.setRangeLimits(0.0, axis_.duration, juce::dontSendNotification);
    scroll_.setCurrentRange(axis_.start, axis_.length, juce::dontSendNotification);
    waveform_.axisChanged();
    tempo_.repaint();
}

void PluginEditor::showRange(double start, double length) {
    zoomTargetLength_ = 0;
    axis_.set(start, length);
    axisChanged();
    refresh();
}

// Transicion corta (unos 150 ms) para no perder de vista donde se estaba.
void PluginEditor::zoomTo(double factor, double around) {
    TimeAxis target = axis_;
    if (zoomTargetLength_ > 0) target.set(zoomTargetStart_, zoomTargetLength_);
    target.zoom(factor, around);
    zoomTargetStart_ = target.start;
    zoomTargetLength_ = target.length;
}

void PluginEditor::timerCallback() {
    if (controller_.revision() != revision_) refresh();
    tickListening();
    autoUpdate(juce::Time::getMillisecondCounter());
    if (hintTicks_ > 0 && --hintTicks_ == 0) hint_.clear(), refresh();
    if (state_.busy != JobKind::none) progress_ = controller_.progress();
    if (zoomTargetLength_ > 0) {
        const double length = axis_.length * std::pow(zoomTargetLength_ / axis_.length, 0.45);
        const double start = axis_.start + (zoomTargetStart_ - axis_.start) * 0.55;
        const bool done = std::abs(length / zoomTargetLength_ - 1) < 0.02;
        axis_.set(done ? zoomTargetStart_ : start, done ? zoomTargetLength_ : length);
        if (done) zoomTargetLength_ = 0;
        axisChanged();
        if (done) refresh();
    }
    const auto& player = controller_.player();
    const double position = state_.song ? juce::jlimit(0.0, axis_.duration, waveform_.model().toView(player.position())) : 0.0;
    if (player.isPlaying() && state_.song) { // seguir al cursor
        if (zoomTargetLength_ <= 0 && (position > axis_.start + axis_.length || position < axis_.start)) {
            axis_.set(position - axis_.length * 0.1, axis_.length);
            axisChanged();
        }
        // El DAW puede no estar procesando el plugin: avisar.
        stalled_ = player.blocksPlayed() == lastBlocks_ ? stalled_ + 1 : 0;
        lastBlocks_ = player.blocksPlayed();
        if (stalled_ == 45 && processor_.showAudioSettings == nullptr)
            say(tx("No llega audio del DAW: selecciona la pista del plugin o pulsa reproducir en el DAW."), colour::accentText);
    }
    waveform_.setPlayhead(position);
    if (!position_.isBeingEdited())
        position_.setText(positionText(state_, player.position()), juce::dontSendNotification);
    lane_.setTime(position);
    words_.setTime(position);
    panel_.chords().setTime(position);
    panel_.lyrics().setTime(position);
    if (state_.lyricsJob != LyricsJob::none) panel_.tick();
    if (ticks_ % 30 == 7 && controller_.lyricsModelReady() != modelSeen_) refresh();
    // El sistema puede cambiar de claro a oscuro, y otra instancia cambiar la preferencia.
    if (++ticks_ % 15 == 0) {
        const auto choice = preferences_.theme();
        const bool dark = choice == ThemeChoice::dark ||
                          (choice == ThemeChoice::system && juce::Desktop::getInstance().isDarkModeActive());
        if ((dark ? 1 : 0) != themeShown_ || dark != colour::dark) applyTheme();
    }
    const juce::String playText(player.isPlaying() ? "Pausa" : "Reproducir");
    if (play_.getButtonText() != playText) play_.setButtonText(playText);
    updateProjectButton();
}

void PluginEditor::updateProjectButton() {
    const double host = processor_.hostBpm();
    if (project_.isVisible() != (host > 0)) {
        project_.setVisible(host > 0);
        resized();
    }
    if (host > 0) {
        project_.setEnabled(state_.song != nullptr && host >= 40 && host <= 240);
        const auto text = "Proyecto: " + bpmText(host);
        if (project_.getButtonText() != text) project_.setButtonText(text);
    }
}

void PluginEditor::updateContext() {
    const bool result = viewResult_shown_;
    const bool pulses = !result && waveform_.showBeats() && waveform_.selectedMarker() >= 0;
    for (auto* b : {&one_, &deleteMarker_, &resetMarker_, &resetAll_, &extendHere_, &cutHere_}) b->setVisible(pulses);
    for (auto* b : {&trim_, &cut_, &silence_, &quieter_, &louder_, &fadeIn_, &fadeOut_}) {
        b->setVisible(result && waveform_.hasSelection());
        b->setEnabled(waveform_.hasSelection() && state_.busy != JobKind::exporting);
    }
    const int marker = waveform_.selectedMarker();
    one_.setEnabled(marker >= 0);
    extendHere_.setEnabled(marker >= 0);
    cutHere_.setEnabled(marker >= 0);
    deleteMarker_.setEnabled(marker >= 0);
    resetMarker_.setEnabled(marker >= 0 && state_.beats->anchor[static_cast<std::size_t>(marker)] >= 0);
    resetAll_.setEnabled(!state_.beatEdits.empty());
    if (state_.busy == JobKind::none && state_.error.isEmpty() && result && waveform_.hasSelection()) {
        const auto [from, to] = waveform_.selection();
        const auto grid = waveform_.model().grid();
        const auto at = [&grid](double beat) {
            const auto bar = grid.barAt(beat);
            return "compás " + std::to_string(bar.number) + ", pulso " +
                   juce::String(beat - bar.start + 1, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".").toStdString();
        };
        say(tx("Selección: de ") + tx(at(from).c_str()) + " a " + tx(at(to).c_str()) + " (" +
                bpmText(to - from) + " pulsos).",
            colour::accentText);
    }
    layoutStrip();
}

// Los botones de lo elegido flotan sobre la onda: solo cuando hay algo elegido.
void PluginEditor::layoutStrip() {
    std::vector<std::pair<juce::Button*, int>> shown;
    const std::pair<juce::Button*, int> all[] = {{&one_, 92},    {&deleteMarker_, 60}, {&resetMarker_, 92}, {&resetAll_, 126},
                                                 {&extendHere_, 90}, {&cutHere_, 86},  {&trim_, 76},        {&cut_, 64},
                                                 {&silence_, 72}, {&quieter_, 58},     {&louder_, 58},      {&fadeIn_, 80},
                                                 {&fadeOut_, 94}};
    int width = 4;
    for (const auto& [b, w] : all)
        if (b->isVisible()) shown.emplace_back(b, w), width += w + 4;
    strip_.setVisible(!shown.empty());
    auto area = waveform_.getBounds().removeFromBottom(36).withSizeKeepingCentre(juce::jmin(width, waveform_.getWidth()), 32);
    strip_.setBounds(area);
    area.reduce(4, 2);
    for (const auto& [b, w] : shown) {
        b->setBounds(area.removeFromLeft(w));
        area.removeFromLeft(4);
    }
}

void PluginEditor::refresh() {
    revision_ = controller_.revision();
    const auto previous = state_.song;
    const bool wasResult = viewResult_shown_;
    const ViewModel oldModel = waveform_.model();
    state_ = controller_.snapshot();
    const bool busy = state_.busy != JobKind::none;
    const bool loaded = state_.song != nullptr, analysed = state_.beats != nullptr, done = state_.result != nullptr;
    const auto& player = controller_.player();
    viewResult_shown_ = done && player.useResult();

    ViewModel model{state_, viewResult_shown_};
    if (state_.song != previous) {
        stopListening();
        cancelTapping();
        waveform_.clearBars();
        hadResult_ = outdated_ = false;
        axis_.duration = model.duration();
        axis_.set(0, axis_.duration);
        zoomTargetLength_ = 0;
    } else if (loaded) {
        const double length = axis_.length, centre = axis_.start + length / 2;
        const bool whole = length >= axis_.duration - 1e-6;
        const double mapped = wasResult != viewResult_shown_ && oldModel.hasSong()
                                  ? model.toView(oldModel.toSource(centre)) : centre;
        axis_.duration = model.duration();
        if (whole) axis_.set(0, axis_.duration);
        else axis_.set(mapped - length / 2, length);
    } else {
        axis_.duration = 1;
        axis_.set(0, 1);
    }
    waveform_.setModel(model);
    tempo_.setModel(model);
    waveform_.setPlayhead(loaded ? juce::jlimit(0.0, axis_.duration, model.toView(player.position())) : 0.0);
    axisChanged();
    if (barStrip_.isVisible() && !barStrip_.editing()) updateBarStrip();
    if (state_.lost > lostSeen_) hint(tx("Un ajuste tuyo ya no se puede aplicar: mira «Revisar» (o Deshacer)."));
    lostSeen_ = state_.lost;

    songName_.setText(state_.songFile == juce::File() ? tx("pipoTempoIA") : state_.songFile.getFileName(), juce::dontSendNotification);
    juce::String info;
    if (loaded)
        info = clockText(state_.song->audio->duration()) + tx("  ·  ") + juce::String(state_.song->audio->sampleRate / 1000.0) + " kHz" +
               (state_.analysis && state_.analysis->classic ? tx("  ·  método clásico") : juce::String());
    else
        info = tx("Lleva una canción a un tempo fijo");
    songInfo_.setText(info, juce::dontSendNotification);

    const bool latin = preferences_.get("latino", 1) != 0;
    modelSeen_ = state_.lyricsModel;
    lane_.setData(model, latin, preferences_.get("simples", 0) != 0);
    words_.setData(model);
    words_.setVisible(words_.hasLines());
    panel_.setData(state_, viewResult_shown_);
    // Se abre solo, una vez por cancion, cuando hay algo que decidir.
    if (loaded && analysed && !busy && openedFor_ != state_.song.get()) {
        const auto& items = panel_.review().items();
        if (std::any_of(items.begin(), items.end(), [](const ReviewItem& i) { return i.worthOpening(); })) {
            openedFor_ = state_.song.get();
            panel_.show(PanelTab::review);
        }
    }
    // Un resultado que desaparece por un cambio queda pendiente de actualizar.
    const auto timing = state_.beats ? juce::String::toHexString(static_cast<juce::int64>(state_.beats->analysis.map.beatTimes().size())) +
                                           " " + juce::String(state_.settings.targetBpm) + " " + state_.undoName + " " +
                                           juce::String(state_.beats->analysis.map.beatAt(state_.song->audio->duration() / 2), 4)
                                     : juce::String();
    if (timing != timingSeen_) changedAt_ = juce::Time::getMillisecondCounter(); // otro cambio: la pausa vuelve a empezar
    timingSeen_ = timing;
    if (done) {
        hadResult_ = true;
        outdated_ = false;
    } else if (hadResult_ && analysed && state_.busy != JobKind::process && state_.busy != JobKind::edit) {
        if (!outdated_) changedAt_ = juce::Time::getMillisecondCounter();
        outdated_ = true;
        hadResult_ = false;
    }
    if (state_.error.isNotEmpty()) outdated_ = false;
    const double now = state_.song ? juce::jlimit(0.0, axis_.duration, model.toView(controller_.player().position())) : 0.0;
    lane_.setTime(now);
    words_.setTime(now);
    panel_.chords().setTime(now);
    panel_.lyrics().setTime(now);

    juce::String message;
    auto tint = colour::dim;
    if (busy) {
        switch (state_.busy) {
            case JobKind::load: message = tx("Cargando y analizando…"); break;
            case JobKind::analyse: message = tx("Analizando el pulso…"); break;
            case JobKind::retrack: message = tx("Recalculando el pulso…"); break;
            case JobKind::stems: message = tx("Comprobando las pistas…"); break;
            case JobKind::process: message = tx("Ajustando el tempo…"); break;
            case JobKind::edit: message = tx("Aplicando los cambios…"); break;
            case JobKind::exporting: message = tx("Guardando…"); break;
            case JobKind::none: break;
        }
        tint = colour::text;
    } else if (state_.error.isNotEmpty()) {
        message = tx("⚠ ") + state_.error;
        tint = colour::error;
    } else if (state_.lyricsError.isNotEmpty() && state_.lyrics) {
        message = tx("⚠ ") + state_.lyricsError;
        tint = colour::error;
    } else if (state_.lyricsNotice.isNotEmpty()) {
        message = state_.lyricsNotice;
        tint = colour::text;
    } else if (hint_.isNotEmpty() && !outdated_) {
        message = hint_;
        tint = colour::text;
    } else if (outdated_) {
        message = (hint_.isNotEmpty() ? hint_ + " " : juce::String()) + tx("El resultado está sin actualizar: se actualiza solo…");
        tint = colour::accentText;
    } else if (done && !viewResult_shown_ && !waveform_.markersVisible()) {
        message = tx("Aquí el metrónomo sigue a la canción porque todavía no está enderezada. El resultado, en «Resultado».");
    } else if (done && viewResult_shown_) {
        const auto& r = *state_.result;
        message = tx("Listo: ") + bpmText(r.plan.targetBpm) + " BPM.";
        tint = colour::text;
        if (r.verification) {
            const auto& v = *r.verification;
            // La comprobacion usa el detector sencillo, que a veces se va al contratiempo: su peor
            // caso no dice nada del audio y, si no cuadra, tampoco se puede concluir que este mal.
            const auto ms = [](double value) { return value < 1 ? juce::String("menos de 1") : juce::String(juce::roundToInt(value)); };
            if (v.medianErrorMs <= 10 && std::abs(v.driftBpm) <= 0.05)
                message << " El pulso queda a " << ms(v.medianErrorMs) << tx(" ms de la rejilla (típico).");
            else
                message << tx(" La comprobación automática no es concluyente: escúchalo con el metrónomo.");
        } else {
            message << tx(" No se pudo comprobar solo: escúchalo con el metrónomo.");
        }
        if (r.clipped > 0) message = tx("⚠ Hay picos recortados: usa 32 bits float. ") + message;
        if (state_.notice.isNotEmpty()) message << " " << state_.notice;
    } else if (state_.notice.isNotEmpty()) {
        message = tx("⚠ ") + state_.notice;
        tint = colour::accentText;
    } else if (analysed) {
        message = waveform_.markersVisible()
                      ? tx("Arrastra un pulso para corregirlo; doble clic añade uno.")
                      : done ? tx("Cada número es el primer tiempo de un compás: arrástralo si no cae en su sitio.")
                             : tx("Elige el BPM y pulsa Procesar.");
    } else if (!loaded) {
        message = tx("Arrastra aquí un WAV, AIFF, MP3 o FLAC.");
    }
    say(message, tint);
    cancel_.setVisible(busy);
    progressBar_.setVisible(busy);

    const bool editable = loaded && state_.busy != JobKind::exporting;
    if (!bpm_.hasKeyboardFocus(true)) {
        const double target = state_.settings.targetBpm;
        bpm_.setText(target > 0 ? bpmText(target) : analysed ? bpmText(Controller::suggestedBpm(*state_.analysis)) : juce::String(), false);
    }
    bpm_.setTextToShowWhenEmpty(tx("—"), colour::faint);
    bpm_.setEnabled(editable);
    juce::String found;
    if (analysed) { // el intervalo solo cuando dice algo
        const auto& a = state_.beats->analysis;
        found = "Detectado: " + juce::String(a.medianBpm, 2);
        if (a.maxBpm - a.minBpm >= 0.5) found << " (" << juce::String(a.minBpm, 1) << tx(" – ") << juce::String(a.maxBpm, 1) << ")";
    }
    detected_.setText(found, juce::dontSendNotification);
    half_.setEnabled(editable && analysed);
    twice_.setEnabled(editable && analysed);
    suggested_.setEnabled(editable && analysed);
    suggested_.setButtonText(analysed ? "Sugerido: " + bpmText(Controller::suggestedBpm(*state_.analysis)) : juce::String("Sugerido"));
    bar_.setEnabled(editable);
    const int bars = state_.settings.beatsPerBar;
    const auto automatic = analysed ? tx("Auto: ") + pipo::metreName(state_.analysis->metre.metre) +
                                          (state_.analysis->metre.ambiguous ? " ?" : "")
                                    : tx("Automático");
    bar_.changeItemText(1, automatic);
    const int metre = state_.settings.metre;
    const int ids[] = {1, 2, 3, 4, 5}; // por pipo::Metre
    if (metre > 0 || bars == pipo::kAutoBeatsPerBar) {
        bar_.setSelectedId(ids[metre], juce::dontSendNotification);
        if (metre == 0) bar_.setText(automatic, juce::dontSendNotification);
    } else { // estado antiguo con pulsos por compas
        bar_.setSelectedId(0, juce::dontSendNotification);
        bar_.setText(juce::String(bars) + " pulsos", juce::dontSendNotification);
    }
    // Que mide el BPM y que hay que poner en el DAW.
    const double quarters = analysed ? state_.metre.quartersPerBeat : 1.0;
    bpmLabel_.setText(quarters > 1.25 ? tx("BPM destino (negra con puntillo)")
                      : quarters < 0.75 ? tx("BPM destino (corchea)") : tx("BPM destino (negra)"),
                      juce::dontSendNotification);
    const double chosen = chosenBpm(state_);
    unit_.setText(analysed && chosen > 0 ? "En el DAW: " + bpmText(dawBpm(state_, chosen)) + " negras/min" : juce::String(),
                  juce::dontSendNotification);
    const int offset = state_.settings.downbeatOffset;
    oneLabel_.setText(tx("Mover el 1") + (offset == 0 ? juce::String()
                                                      : " (" + juce::String(offset > 0 ? "+" : "") + juce::String(offset) + ")"),
                      juce::dontSendNotification);
    downEarlier_.setEnabled(editable && analysed);
    downLater_.setEnabled(editable && analysed);

    process_.setButtonText(loaded && !analysed && !busy ? "Analizar" : outdated_ ? "Actualizar" : "Procesar");
    process_.setEnabled(!busy && loaded);
    addStems_.setEnabled(!busy && loaded);
    clearStems_.setEnabled(!state_.stems.isEmpty());
    juce::StringArray names;
    for (const auto& s : state_.stems) names.add(s.getFileNameWithoutExtension());
    stemsInfo_.setText(names.isEmpty() ? tx("Opcional: voz, bajo… Suéltalas aquí.")
                                       : juce::String(names.size()) + (names.size() == 1 ? " pista: " : " pistas: ") +
                                             names.joinIntoString(", "),
                       juce::dontSendNotification);

    viewOriginal_.setEnabled(loaded);
    viewResult_.setEnabled(done);
    viewOriginal_.setToggleState(loaded && !viewResult_shown_, juce::dontSendNotification);
    viewResult_.setToggleState(viewResult_shown_, juce::dontSendNotification);
    undo_.setEnabled(state_.canUndo);
    redo_.setEnabled(state_.canRedo);
    undo_.setTooltip(tx("Deshacer") + (state_.canUndo ? ": " + state_.undoName : juce::String()) + " (" PIPO_COMMAND " + Z)");
    redo_.setTooltip(tx("Rehacer") + (state_.canRedo ? ": " + state_.redoName : juce::String()) + tx(" (Mayús + " PIPO_COMMAND " + Z)"));
    const bool respect = state_.settings.respectChanges;
    const bool mixed = std::any_of(state_.sections.begin(), state_.sections.end(),
                                   [respect](const SectionEntry& e) { return (e.mode != 0) != respect; });
    fixed_.setToggleState(!respect, juce::dontSendNotification);
    respect_.setToggleState(respect, juce::dontSendNotification);
    fixed_.setEnabled(editable && analysed);
    respect_.setEnabled(editable && analysed && (respect || !state_.sections.empty()));
    mode_.setText(!analysed ? juce::String()
                  : state_.sections.empty() ? tx("No se han detectado cambios.")
                  : mixed ? tx("Con excepciones: ver Revisar.")
                  : respect ? tx("Se conservan, en números enteros.") : tx("Toda la canción igual."),
                  juce::dontSendNotification);
    countIn_.setSelectedId(state_.settings.countBars + 1, juce::dontSendNotification);
    countIn_.setEnabled(editable && analysed);
    complete_.setToggleState(state_.settings.completeBars, juce::dontSendNotification);
    countClicks_.setToggleState(state_.settings.countClicks, juce::dontSendNotification);
    complete_.setEnabled(editable && analysed);
    countClicks_.setEnabled(editable && analysed && state_.settings.countBars > 0);
    tapHere_.setEnabled(editable && done);
    acceptAll_.setEnabled(editable && std::any_of(state_.bars.begin(), state_.bars.end(), [](const BarEntry& e) {
                              return !e.chosen && e.recommended != 0 && e.issue.kind != pipo::BarIssue::Kind::slip &&
                                     e.issue.kind != pipo::BarIssue::Kind::unclear;
                          }));
    { // en que se basa el compas elegido
        juce::String why;
        if (analysed) {
            const auto& m = state_.metre;
            why << tx("Compás ") << pipo::metreName(m.metre);
            if (state_.settings.metre != 0 || state_.settings.beatsPerBar != pipo::kAutoBeatsPerBar) why << tx(": elegido a mano.");
            else if (m.ambiguous) why << tx(": no está claro, podría ser ") << pipo::metreName(m.alternative) << ".";
            else why << tx(": seguridad del ") << juce::roundToInt(m.confidence * 100) << " %.";
        }
        metreInfo_.setText(why, juce::dontSendNotification);
    }
    curve_.setToggleState(preferences_.get("curva", 0) != 0, juce::dontSendNotification);
    beats_.setToggleState(waveform_.showBeats(), juce::dontSendNotification);
    beats_.setEnabled(analysed && !viewResult_shown_);
    lower_.setEnabled(loaded);
    taller_.setEnabled(loaded);
    marker_.setEnabled(analysed);
    tapHere_.setEnabled(analysed);
    position_.setColour(juce::Label::textColourId, colour::text);
    position_.setColour(juce::Label::outlineColourId, colour::line);
    position_.setEnabled(analysed);
    if (!position_.isBeingEdited())
        position_.setText(analysed ? positionText(state_, player.position()) : juce::String(), juce::dontSendNotification);
    position_.setVisible(analysed);
    waveform_.setPullUnit(pullBeats());
    {   // Lo que se jala se llama segun el compas.
        const double quarters = analysed ? state_.metre.quartersPerBeat : 1.0;
        pullUnit_.changeItemText(2, tx(quarters > 1.25 ? "Jalar: negra con p." : quarters < 0.75 ? "Jalar: corchea" : "Jalar: negra"));
        pullUnit_.changeItemText(3, tx(quarters < 0.75 ? "Jalar: semicorchea" : "Jalar: corchea"));
        const int id = pullUnit_.getSelectedId() > 0 ? pullUnit_.getSelectedId() : preferences_.get("jalar", 2);
        pullUnit_.setSelectedId(0, juce::dontSendNotification);
        pullUnit_.setSelectedId(id, juce::dontSendNotification);
    }
    restore_.setEnabled(!state_.beatEdits.empty() || !state_.clips.empty() || offset != 0 || bars != pipo::kAutoBeatsPerBar ||
                        !state_.barChoices.empty() || !state_.dismissed.empty());
    play_.setEnabled(loaded);
    rewind_.setEnabled(loaded);
    metronome_.setToggleState(player.metronome(), juce::dontSendNotification);
    metronome_.setEnabled(analysed);
    volume_.setValue(player.volume(), juce::dontSendNotification);
    grid_.setEnabled(analysed);
    {   // Las divisiones se llaman segun lo que dura un tiempo en este compas.
        const double quarters = analysed ? state_.metre.quartersPerBeat : 1.0;
        const bool two = analysed && waveform_.model().dotted();
        const char* const* names;
        static const char* const simple[] = {"negra", "corchea", "semicorchea", "tresillo de corcheas"};
        static const char* const compound[] = {"negra con puntillo", "corchea", "semicorchea", "corchea"};
        static const char* const eighths[] = {"corchea", "semicorchea", "fusa", "tresillo de semicorcheas"};
        names = two ? compound : quarters < 0.75 ? eighths : simple;
        for (int i = 0; i < 4; ++i)
            grid_.changeItemText(static_cast<int>(GridKind::quarter) + i, "Rejilla: " + tx(names[i]));
        grid_.setItemEnabled(static_cast<int>(GridKind::triplet), !two); // en dos, ya es la corchea
        // Cambiar el nombre de un elemento no cambia el texto mostrado: se vuelve a elegir. No se puede
        // preguntar al desplegable cual estaba, porque con el nombre nuevo ya no lo reconoce.
        const auto shown = two && gridKind_ == GridKind::triplet ? GridKind::eighth : gridKind_;
        grid_.setSelectedId(static_cast<int>(shown), juce::dontSendNotification);
        waveform_.setGrid(shown);
    }
    magnet_.setEnabled(analysed && !viewResult_shown_);
    zoomIn_.setEnabled(loaded);
    zoomOut_.setEnabled(loaded);
    zoomAll_.setEnabled(loaded);
    drag_.setFiles(done ? state_.result->files : juce::Array<juce::File>());
    drag_.setEnabled(done && !busy);
    save_.setEnabled(done && !busy);
    format_.setSelectedId(state_.settings.float32 ? 2 : 1, juce::dontSendNotification);
    format_.setEnabled(state_.busy != JobKind::exporting);
    {   // Con cambios de tempo, el audio solo no basta: se dice que escribir en el DAW.
        const auto marks = done ? tempoMarks(state_) : std::vector<TempoMark>();
        const bool changes = marks.size() > 1;
        map_.setVisible(changes);
        saveMap_.setVisible(changes);
        // Corto, para que quepa: solo lo que cambia en cada compas.
        juce::StringArray parts;
        for (std::size_t i = 0; changes && i < marks.size(); ++i) {
            const auto& m = marks[i];
            juce::String part(m.bar);
            part << ": ";
            const bool tempo = i == 0 || m.bpm != marks[i - 1].bpm;
            if (tempo) part << bpmText(m.bpm);
            if (i > 0 && (m.numerator != marks[i - 1].numerator || m.denominator != marks[i - 1].denominator))
                part << (tempo ? " " : "") << m.numerator << "/" << m.denominator;
            parts.add(part);
        }
        const auto text = changes ? tx("En el DAW (compás: tempo)\n") + parts.joinIntoString(tx(" · ")) : juce::String();
        map_.setColour(juce::Label::textColourId, colour::text);
        map_.setText(text, juce::dontSendNotification);
        map_.setTooltip(changes ? tempoMapText(state_) : juce::String());
    }
    updateProjectButton();
    updateContext();
    resized();
    repaint();
}

void PluginEditor::paint(juce::Graphics& g) {
    if (backdrop_.getWidth() != getWidth() || backdrop_.getHeight() != getHeight()) {
        backdrop_ = juce::Image(juce::Image::RGB, juce::jmax(1, getWidth()), juce::jmax(1, getHeight()), false);
        juce::Graphics b(backdrop_);
        b.fillAll(colour::background);
        drawGlass(b, topPanel_, 14);
        drawGlass(b, inspectorPanel_, 16);
        drawGlass(b, transportPanel_, 16);
    }
    g.drawImageAt(backdrop_, 0, 0);
}

void PluginEditor::paintOverChildren(juce::Graphics& g) {
    if (!state_.song && !guide_.isVisible()) {
        g.setColour(colour::dim);
        g.setFont(uiFont(20.0f));
        g.drawFittedText(state_.busy != JobKind::none ? tx("Cargando…") : tx("Suelta aquí una canción\no pulsa «Abrir canción…»"),
                         waveform_.getBounds(), juce::Justification::centred, 2);
    }
    if (dropHover_) {
        g.setColour(colour::accentLine);
        g.strokePath(squircle(getLocalBounds().toFloat().reduced(2), 12), juce::PathStrokeType(2.0f));
        if (state_.song) g.strokePath(squircle(stemsArea_.toFloat(), 8), juce::PathStrokeType(2.0f));
    }
}

int PluginEditor::advancedHeight(int width) const { return width >= 640 ? 4 * 32 : 8 * 32; }

void PluginEditor::layoutAdvanced() {
    const int width = advanced_.getWidth();
    const int column = width >= 640 ? width / 2 : width;
    int index = 0;
    const auto next = [&] {
        const int perRow = width >= 640 ? 2 : 1;
        juce::Rectangle<int> cell((index % perRow) * column, (index / perRow) * 32, column, 32);
        ++index;
        return cell.reduced(4, 2);
    };
    auto c = next();
    barLabel_.setBounds(c.removeFromLeft(90));
    bar_.setBounds(c);
    c = next();
    oneLabel_.setBounds(c.removeFromLeft(juce::jmax(90, c.getWidth() - 80)));
    downEarlier_.setBounds(c.removeFromLeft(36));
    c.removeFromLeft(4);
    downLater_.setBounds(c.removeFromLeft(36));
    c = next();
    magnet_.setBounds(c.removeFromRight(80));
    c.removeFromRight(6);
    grid_.setBounds(c);
    c = next();
    complete_.setBounds(c.removeFromLeft(c.getWidth() / 2 - 2));
    c.removeFromLeft(4);
    countClicks_.setBounds(c);
    c = next();
    curve_.setBounds(c.removeFromLeft(c.getWidth() / 2 - 2));
    c.removeFromLeft(4);
    tapHere_.setBounds(c);
    c = next();
    restore_.setBounds(c.removeFromLeft(c.getWidth() / 2 - 2));
    metreInfo_.setBounds(next());
    acceptAll_.setBounds(next());
}

void PluginEditor::layoutInspector(juce::Rectangle<int> r) {
    const auto row = [&r](int height, int gap) {
        auto x = r.removeFromTop(height);
        r.removeFromTop(gap);
        return x;
    };
    const auto halves = [](juce::Rectangle<int> x, juce::Component& a, juce::Component& b) {
        a.setBounds(x.removeFromLeft(x.getWidth() / 2 - 2));
        x.removeFromLeft(4);
        b.setBounds(x);
    };
    bpmLabel_.setBounds(row(16, 0));
    bpm_.setBounds(row(48, 0));
    detected_.setBounds(row(15, 0));
    unit_.setBounds(row(15, 4));
    halves(row(26, 4), half_, twice_);
    if (project_.isVisible()) halves(row(26, 8), suggested_, project_);
    else suggested_.setBounds(row(26, 8));
    fixed_.setBounds(row(28, 2));
    respect_.setBounds(row(28, 1));
    mode_.setBounds(row(16, 7));
    countIn_.setBounds(row(28, 8));
    process_.setBounds(row(40, 8));
    const int stemsTop = r.getY();
    auto x = row(26, 2);
    clearStems_.setVisible(!state_.stems.isEmpty());
    if (clearStems_.isVisible()) {
        clearStems_.setBounds(x.removeFromRight(56));
        x.removeFromRight(4);
    }
    addStems_.setBounds(x);
    stemsInfo_.setBounds(row(18, 0));
    stemsArea_ = {r.getX() - 4, stemsTop - 4, r.getWidth() + 8, r.getY() - stemsTop + 6};
    // Exportar, pegado abajo.
    format_.setBounds(r.removeFromBottom(26));
    r.removeFromBottom(4);
    save_.setBounds(r.removeFromBottom(28));
    r.removeFromBottom(6);
    if (map_.isVisible()) {
        drag_.setBounds(r.removeFromBottom(juce::jmin(40, r.getHeight())));
        r.removeFromBottom(4);
        saveMap_.setBounds(r.removeFromBottom(juce::jmin(26, r.getHeight())));
        r.removeFromBottom(2);
        map_.setBounds(r.removeFromBottom(juce::jmin(62, r.getHeight())));
    } else {
        drag_.setBounds(r.removeFromBottom(juce::jmin(58, r.getHeight())));
    }
}

void PluginEditor::resized() {
    const auto oldTop = topPanel_, oldInspector = inspectorPanel_, oldTransport = transportPanel_;
    auto area = getLocalBounds().reduced(8, 6);

    topPanel_ = area.removeFromTop(44);
    area.removeFromTop(6);
    {
        auto r = topPanel_.reduced(8, 6);
        open_.setBounds(r.removeFromLeft(118));
        r.removeFromLeft(12);
        const auto right = [&r](juce::Component& c, int width, int gap) {
            c.setBounds(r.removeFromRight(width));
            r.removeFromRight(gap);
        };
        right(menu_, 64, 4);
        right(help_, 32, 14);
        right(redo_, 76, 4);
        right(undo_, 82, 14);
        right(viewResult_, 92, 2);
        right(viewOriginal_, 130, 8);
        right(position_, 64, 8);
        songName_.setBounds(r.removeFromTop(17));
        songInfo_.setBounds(r);
    }

    inspectorPanel_ = area.removeFromRight(224);
    area.removeFromRight(8);
    layoutInspector(inspectorPanel_.reduced(10, 8));

    auto status = area.removeFromBottom(22);
    if (cancel_.isVisible()) {
        cancel_.setBounds(status.removeFromRight(86));
        status.removeFromRight(8);
        progressBar_.setBounds(status.removeFromRight(180).reduced(0, 4));
        status.removeFromRight(8);
    }
    message_.setBounds(status.reduced(4, 0));

    // El panel nunca le quita a la onda mas del 45 % de la ventana abierto (60 % cerrado).
    constexpr int kControls = 38, kLane = 20, kScroll = 10, kGaps = 8, kDivider = 8, kClosed = BottomPanel::kTabs - 2;
    const int words = words_.isVisible() ? 20 : 0;
    const int fixed = kControls + kLane + kScroll + kGaps + words;
    const bool open = panel_.isOpen();
    int panelHeight = kClosed;
    if (open) {
        const int most = area.getHeight() - fixed - kDivider - juce::roundToInt(std::ceil(getHeight() * 0.455));
        int wanted = juce::jlimit(150, 280, getHeight() * 28 / 100);
        // Si "Revisar" tiene poco que decir, el panel no ocupa de mas: la onda lo aprovecha.
        if (panel_.tab() == PanelTab::review && !panel_.review().advancedOpen())
            wanted = juce::jmin(wanted, juce::jmax(120, BottomPanel::kTabs + 10 + panel_.review().contentHeight()));
        if (preferences_.get("panelAlto", 0) > 0) wanted = preferences_.get("panelAlto", 0);
        panelHeight = juce::jmax(120, juce::jmin(wanted, most));
    }
    panel_.setBounds(area.removeFromBottom(panelHeight));
    divider_.setVisible(open);
    if (open) divider_.setBounds(area.removeFromBottom(kDivider));
    else area.removeFromBottom(2);

    transportPanel_ = area.removeFromBottom(kControls);
    area.removeFromBottom(3);
    {
        auto r = transportPanel_.reduced(6, 4);
        const auto left = [&r](juce::Component& c, int width, int gap) {
            c.setBounds(r.removeFromLeft(width));
            r.removeFromLeft(gap);
        };
        const auto right = [&r](juce::Component& c, int width, int gap) {
            c.setBounds(r.removeFromRight(width));
            r.removeFromRight(gap);
        };
        left(rewind_, 34, 4);
        left(play_, 84, 6);
        left(metronome_, 98, 6);
        right(zoomAll_, 44, 3);
        right(zoomIn_, 28, 3);
        right(zoomOut_, 28, 12);
        right(taller_, 56, 3);
        right(lower_, 56, 8);
        beats_.setVisible(!viewResult_shown_);
        pullUnit_.setVisible(viewResult_shown_);
        if (viewResult_shown_) right(pullUnit_, 122, 6);
        else right(beats_, 100, 6);
        right(marker_, 92, 6);
        volume_.setBounds(r.withWidth(juce::jmax(0, juce::jmin(r.getWidth(), 120))));
    }

    scroll_.setBounds(area.removeFromBottom(kScroll).reduced(2, 0));
    area.removeFromBottom(2);
    paste_.setBounds(getLocalBounds());
    guide_.setBounds(getLocalBounds());
    if (words_.isVisible()) {
        words_.setBounds(area.removeFromBottom(19));
        area.removeFromBottom(1);
    }
    lane_.setBounds(area.removeFromBottom(kLane));
    area.removeFromBottom(2);
    // La curva de tempo solo cuando hay cambios (o se pide), y si sigue quedando onda de sobra.
    const int least = juce::roundToInt(std::ceil(getHeight() * (open ? 0.455 : 0.605)));
    const int room = area.getHeight() - least - 4;
    const bool wanted = preferences_.get("curva", 0) != 0 || (state_.result && map_.isVisible());
    tempo_.setVisible(wanted && room >= 36);
    if (tempo_.isVisible()) {
        tempo_.setBounds(area.removeFromBottom(juce::jmin(room, 96)));
        area.removeFromBottom(4);
    }
    waveform_.setBounds(area);
    layoutStrip();
    taps_.setSize(TapCard::kWidth, TapCard::kHeight);
    placeFloating(taps_, "tarjeta",
                  {waveform_.getBounds().getCentreX() - TapCard::kWidth / 2, waveform_.getBounds().getBottom() - TapCard::kHeight - 8});
    if (barStrip_.isVisible()) placeFloating(barStrip_, "tira", stripPlace());

    if (topPanel_ != oldTop || inspectorPanel_ != oldInspector || transportPanel_ != oldTransport) backdrop_ = {};
}

} // namespace pipoapp
