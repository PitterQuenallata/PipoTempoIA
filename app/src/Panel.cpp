#include "Panel.h"

#include <cmath>

#include "Export.h"
#include "Text.h"
#include "Theme.h"

namespace pipoapp {

// --- Avisos ---

std::vector<Doubt> visibleDoubts(const Snapshot& s) {
    std::vector<Doubt> out;
    if (!s.analysis) return out;
    const auto& a = s.analysis->analysis;
    const bool otherBar = s.grid.beatsPerBar != a.beatsPerBar; // las marcas de compas eran para otro compas
    std::vector<Doubt> all;
    for (const auto& [from, to] : s.unsure) all.push_back({from, to, false, true});
    for (const auto& r : a.doubtful) {
        // Lo que ya se volvio a contar entre primeros tiempos fiables no necesita aviso.
        if (std::any_of(s.recounts.begin(), s.recounts.end(), [&](const pipo::Recount& c) {
                return c.kind != pipo::Recount::Kind::unclear && r.from >= c.from - 6 && r.to <= c.to + 6;
            }))
            continue;
        const bool bar = r.reason == "compas irregular";
        if (bar) {
            if (otherBar) continue;
            // Si los compases raros de ese tramo ya se completaron, no queda nada que avisar.
            bool found = false, pending = false;
            for (const auto& e : s.bars)
                if (e.id >= r.from - 4 && e.id <= r.to + 4) found = true, pending = pending || e.action == 0;
            if (found && !pending) continue;
        }
        all.push_back({r.from, r.to, bar});
    }
    std::sort(all.begin(), all.end(), [](const Doubt& x, const Doubt& y) { return x.from < y.from; });
    for (const auto& d : all) {
        if (!out.empty() && d.from <= out.back().to + 2) { // solapados o seguidos: uno solo
            out.back().to = std::max(out.back().to, d.to);
            out.back().bar = out.back().bar && d.bar;
            out.back().count = out.back().count || d.count;
        } else {
            out.push_back(d);
        }
    }
    out.erase(std::remove_if(out.begin(), out.end(), [&](const Doubt& d) {
                  for (const auto& ok : s.dismissed)
                      if (d.from >= ok.from - 0.5 && d.to <= ok.to + 0.5) return true;
                  return false;
              }), out.end());
    return out;
}

// --- Revisar ---

namespace {
int textWidth(const juce::String& text, float size = 13.5f, bool bold = false) {
    return juce::roundToInt(juce::GlyphArrangement::getStringWidth(uiFont(size, bold), text));
}
void setUp(juce::TextButton& b, const juce::String& text, const juce::String& name) {
    b.setButtonText(text);
    b.setTitle(name);
    b.setTooltip(name);
}
} // namespace

ReviewRow::ReviewRow(const ReviewItem& item, std::function<void(const ReviewAction&)> run, std::function<void()> listen,
                     std::function<void()> expand)
    : item_(item) {
    title_.setText(item.title, juce::dontSendNotification);
    title_.setFont(uiFont(13.5f, true));
    title_.setTooltip(item.title);
    detail_.setText(item.detail, juce::dontSendNotification);
    detail_.setFont(uiFont(12.5f));
    detail_.setTooltip(item.detail);
    for (auto* l : {&title_, &detail_}) {
        l->setBorderSize({0, 0, 0, 0});
        l->setMinimumHorizontalScale(0.85f);
        addAndMakeVisible(*l);
    }
    title_.setColour(juce::Label::textColourId, colour::text);
    detail_.setColour(juce::Label::textColourId, colour::dim);
    setUp(listen_, tx("▶ Escuchar"), tx("Escuchar este sitio con el metrónomo"));
    listen_.onClick = std::move(listen);
    setUp(primary_, item.primary.text, item.primary.name);
    primary_.onClick = [run, action = item.primary] { run(action); };
    setUp(more_, tx("Más ▾"), tx("Más opciones"));
    more_.onClick = std::move(expand);
    more_.setVisible(!item.more.empty());
    for (auto* b : {&listen_, &primary_}) addAndMakeVisible(*b);
    addChildComponent(more_);
    more_.setVisible(!item.more.empty());
    for (const auto& action : item.more) {
        auto b = std::make_unique<juce::TextButton>();
        setUp(*b, action.text, action.name);
        b->onClick = [run, action] { run(action); };
        addChildComponent(*b);
        extra_.push_back(std::move(b));
    }
    setTitle(item.title);
    setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
}

void ReviewRow::setTimes(const juce::String& clock) {
    title_.setText(clock + tx("  ·  ") + item_.title, juce::dontSendNotification);
}

void ReviewRow::setListening(bool on) {
    listen_.setButtonText(on ? tx("■ Parar") : tx("▶ Escuchar"));
    listen_.setToggleState(on, juce::dontSendNotification);
}

void ReviewRow::setExpanded(bool on) {
    expanded_ = on && !extra_.empty();
    more_.setButtonText(expanded_ ? tx("Menos ▴") : tx("Más ▾"));
    for (auto& b : extra_) b->setVisible(expanded_);
}

int ReviewRow::primaryWidth() const { return juce::jlimit(96, 170, textWidth(item_.primary.text) + 24); }

int ReviewRow::moreRows(int width, bool place) {
    int x = 8, rows = 0;
    const int top = place ? getHeight() : 0;
    for (auto& b : extra_) {
        const int w = juce::jmin(width - 16, textWidth(b->getButtonText()) + 24);
        if (x + w > width - 8 && x > 8) x = 8, ++rows;
        if (place) b->setBounds(x, top, w, 28);
        x += w + 4;
    }
    return extra_.empty() ? 0 : rows + 1;
}

int ReviewRow::heightFor(int width) const {
    const bool wrapped = width - primaryWidth() - 96 - 74 - 24 < 220;
    int height = wrapped ? 74 : 44;
    if (expanded_) height += const_cast<ReviewRow*>(this)->moreRows(width, false) * 30 + 4;
    return height;
}

void ReviewRow::resized() {
    const int width = getWidth();
    auto r = getLocalBounds().reduced(8, 0);
    const bool wrapped = width - primaryWidth() - 96 - 74 - 24 < 220;
    auto top = r.removeFromTop(44);
    auto buttons = wrapped ? r.removeFromTop(30) : top;
    const int inset = wrapped ? 1 : 8;
    const auto right = [&](juce::Component& c, int w) {
        c.setBounds(buttons.removeFromRight(w).reduced(0, inset));
        buttons.removeFromRight(4);
    };
    right(more_, 74);
    right(primary_, primaryWidth());
    right(listen_, 96);
    auto text = wrapped ? top : buttons.withTrimmedRight(4);
    text = text.reduced(0, 4);
    title_.setBounds(text.removeFromTop(19));
    detail_.setBounds(text);
    if (expanded_) {
        int x = 8, y = wrapped ? 74 : 44;
        for (auto& b : extra_) {
            const int w = juce::jmin(width - 16, textWidth(b->getButtonText()) + 24);
            if (x + w > width - 8 && x > 8) x = 8, y += 30;
            b->setBounds(x, y, w, 28);
            x += w + 4;
        }
    }
}

void ReviewRow::paint(juce::Graphics& g) {
    g.setColour(colour::ink.withAlpha(colour::dark ? 0.05f : 0.035f));
    g.fillPath(squircle(getLocalBounds().toFloat().withTrimmedBottom(3), 8.0f));
    if (item_.pending()) { // lo que pide una decision lleva la marca dorada
        g.setColour(colour::accentLine);
        g.fillRect(1.0f, 8.0f, 3.0f, juce::jmin(28.0f, getHeight() - 16.0f));
    }
}

ReviewPane::ReviewPane(Controller& controller) : controller_(controller) {
    setTitle("Revisar");
    summary_.setFont(uiFont(14.0f, true));
    summary_.setMinimumHorizontalScale(0.75f);
    summary_.setBorderSize({0, 0, 0, 0});
    addAndMakeVisible(summary_);
    view_.setViewedComponent(&content_, false);
    view_.setScrollBarsShown(true, false);
    view_.setScrollBarThickness(8);
    addAndMakeVisible(view_);
    setUp(advancedButton_, tx("Ajustes avanzados ▸"), tx("Compás, rejilla, imán y otros ajustes"));
    advancedButton_.onClick = [this] { setAdvancedOpen(!advancedOpen_); };
    content_.addAndMakeVisible(advancedButton_);
    addChildComponent(editLabel_);
    addChildComponent(editText_);
    editText_.onReturnKey = [this] { finishEdit(true); };
    editText_.onEscapeKey = [this] { finishEdit(false); };
    setUp(editOk_, tx("Aceptar"), tx("Aplicar"));
    editOk_.onClick = [this] { finishEdit(true); };
    setUp(editCancel_, tx("Cancelar"), tx("No cambiar nada"));
    editCancel_.onClick = [this] { finishEdit(false); };
    addChildComponent(editOk_);
    addChildComponent(editCancel_);
}

void ReviewPane::setAdvanced(juce::Component& box, std::function<int(int)> height) {
    advanced_ = &box;
    advancedHeight_ = std::move(height);
    content_.addChildComponent(box);
}

void ReviewPane::setAdvancedOpen(bool open) {
    advancedOpen_ = open;
    advancedButton_.setButtonText(open ? tx("Ajustes avanzados ▾") : tx("Ajustes avanzados ▸"));
    if (advanced_) advanced_->setVisible(open);
    if (data_.song) setData(data_);
    layoutList();
    if (open && advanced_) view_.setViewPosition(0, juce::jmax(0, advanced_->getBottom() - view_.getHeight()));
}

std::vector<ReviewRow*> ReviewPane::rows() {
    std::vector<ReviewRow*> out;
    for (auto& r : rows_) out.push_back(r.get());
    return out;
}

void ReviewPane::expand(const juce::String& key) {
    for (auto& r : rows_)
        if (r->item().key == key) r->setExpanded(!r->expanded());
    layoutList();
    for (auto& r : rows_) // que las opciones recien abiertas se vean
        if (r->item().key == key && r->getBottom() > view_.getViewPositionY() + view_.getHeight())
            view_.setViewPosition(0, juce::jmin(r->getY(), r->getBottom() - view_.getHeight()));
}

void ReviewPane::setListening(const juce::String& key) {
    listening_ = key;
    for (auto& r : rows_) r->setListening(r->item().key == key);
}

void ReviewPane::setData(const Snapshot& snapshot) {
    data_ = snapshot;
    items_ = reviewItems(snapshot, advancedOpen_);
    summary_.setColour(juce::Label::textColourId, colour::text);
    summary_.setText(reviewSummary(snapshot, items_), juce::dontSendNotification);
    summary_.setTooltip(summary_.getText());
    editLabel_.setColour(juce::Label::textColourId, colour::text);
    editText_.applyColourToAllText(colour::text);
    editText_.setColour(juce::TextEditor::outlineColourId, colour::dim);
    if (editing_ == Edit::bpm || editing_ == Edit::limits)
        if (std::none_of(data_.sections.begin(), data_.sections.end(), [&](const SectionEntry& s) { return s.id == editId_; }))
            finishEdit(false);
    if (editing_ == Edit::move &&
        std::none_of(data_.bars.begin(), data_.bars.end(), [&](const BarEntry& e) { return e.id == editId_; }))
        finishEdit(false);

    juce::String signature(colour::dark ? "o" : "c");
    for (const auto& i : items_) {
        signature << "|" << i.key << i.title << i.detail << i.primary.text << clockText(i.from);
        for (const auto& a : i.more) signature << a.text;
    }
    if (signature == signature_) return; // las filas no se rehacen (ni pierden el foco) sin cambios
    signature_ = signature;
    juce::StringArray open;
    for (auto& r : rows_) {
        if (r->expanded()) open.add(r->item().key);
        r->setVisible(false);
        content_.removeChildComponent(r.get());
    }
    old_ = std::move(rows_); // el boton pulsado puede ser de una fila que se va
    rows_.clear();
    for (const auto& item : items_) {
        const auto key = item.key;
        const double from = item.from, to = item.to;
        auto row = std::make_unique<ReviewRow>(
            item, [this, item](const ReviewAction& a) { run(item, a); },
            [this, key, from, to] { if (onListen) onListen(key, from, to); }, [this, key] { expand(key); });
        row->setTimes(clockText(item.from));
        row->setListening(key == listening_);
        row->setExpanded(open.contains(key));
        content_.addAndMakeVisible(*row);
        rows_.push_back(std::move(row));
    }
    layoutList();
}

void ReviewPane::run(const ReviewItem& item, const ReviewAction& a) {
    switch (a.act) {
        case ReviewAct::none: break;
        case ReviewAct::listen:
            if (onListen && !a.ranges.empty()) onListen(item.key, a.ranges[0].first, a.ranges[0].second);
            break;
        case ReviewAct::respect: controller_.setSectionMode(a.id, 1); break;
        case ReviewAct::straighten: controller_.setSectionMode(a.id, 0); break;
        case ReviewAct::steps: controller_.setSectionMode(a.id, 2); break;
        case ReviewAct::typeTempo: startEdit(Edit::bpm, a.id); break;
        case ReviewAct::typeLimits: startEdit(Edit::limits, a.id); break;
        case ReviewAct::notASection: controller_.removeSection(a.id); break;
        case ReviewAct::bar: controller_.setBarAction(a.id, a.value); break;
        case ReviewAct::moveBar: startEdit(Edit::move, a.id); break;
        case ReviewAct::undo: controller_.undo(); break;
        case ReviewAct::dismiss: controller_.dismissDoubts(a.ranges); break;
        case ReviewAct::before:
        case ReviewAct::after:
            if (onView) onView(a.act == ReviewAct::after);
            if (onListen) onListen(item.key + (a.act == ReviewAct::after ? " despues" : " antes"), item.from, item.to);
            break;
        case ReviewAct::tap:
            if (onTap) onTap(item.from, item.to);
            break;
    }
}

void ReviewPane::layoutList() {
    const int width = juce::jmax(0, view_.getWidth() - view_.getScrollBarThickness() - 2);
    int y = 0;
    for (auto& row : rows_) {
        const int height = row->heightFor(width);
        row->setBounds(0, y, width, height);
        row->resized();
        y += height + 1;
    }
    advancedButton_.setBounds(0, y + 2, 180, 26);
    y += 30;
    if (advanced_ && advancedOpen_) {
        const int height = advancedHeight_ ? advancedHeight_(width) : 0;
        advanced_->setBounds(0, y + 2, width, height);
        y += height + 4;
    }
    content_.setSize(width, y);
}

int ReviewPane::contentHeight() const { return 30 + content_.getHeight() + (editing_ != Edit::none ? 28 : 0); }

void ReviewPane::resized() {
    auto r = getLocalBounds();
    auto head = r.removeFromTop(26);
    summary_.setBounds(head.withTrimmedLeft(2));
    r.removeFromTop(4);
    if (editing_ != Edit::none) {
        auto edit = r.removeFromBottom(28);
        editCancel_.setBounds(edit.removeFromRight(84));
        edit.removeFromRight(4);
        editOk_.setBounds(edit.removeFromRight(84));
        edit.removeFromRight(6);
        editText_.setBounds(edit.removeFromRight(90));
        edit.removeFromRight(8);
        editLabel_.setBounds(edit);
    }
    view_.setBounds(r);
    layoutList();
}

void ReviewPane::startEdit(Edit kind, double id) {
    editing_ = kind;
    editId_ = id;
    editLabel_.setFont(uiFont(13.0f));
    editLabel_.setMinimumHorizontalScale(0.8f);
    juce::String text, label;
    if (kind == Edit::bpm) {
        label = tx("Tempo del tramo (número entero, 40–240):");
        editText_.setInputRestrictions(3, "0123456789");
        for (const auto& s : data_.sections)
            if (s.id == id) text = juce::String(s.bpm);
    } else if (kind == Edit::move) {
        label = tx("Llevar al compás (o compás.tiempo):");
        editText_.setInputRestrictions(8, "0123456789.:");
    } else {
        label = tx("Compases del tramo (desde-hasta):");
        editText_.setInputRestrictions(11, "0123456789-");
        const auto& g = data_.grid;
        if (kind == Edit::limits && data_.beats && !g.time.empty()) {
            for (const auto& s : data_.sections)
                if (s.id == id) {
                    const auto number = [&](double time) {
                        return g.time.barAt(data_.beats->analysis.map.beatAt(time) - g.firstBeat + g.leadBeats + 0.5).number;
                    };
                    text = juce::String(number(s.from) + offset()) + "-" + juce::String(number(s.to) - 1 + offset());
                }
        } else if (selectedBars) {
            if (const auto chosen = selectedBars())
                text = juce::String(chosen->first + offset()) + "-" + juce::String(chosen->second + offset());
        }
    }
    editLabel_.setText(label, juce::dontSendNotification);
    editText_.setTitle(label);
    editText_.setText(text, false);
    editText_.applyColourToAllText(colour::text);
    editText_.setColour(juce::TextEditor::outlineColourId, colour::dim);
    for (juce::Component* c : {static_cast<juce::Component*>(&editLabel_), static_cast<juce::Component*>(&editText_),
                               static_cast<juce::Component*>(&editOk_), static_cast<juce::Component*>(&editCancel_)})
        c->setVisible(true);
    resized();
    if (editText_.isShowing()) editText_.grabKeyboardFocus();
}

void ReviewPane::finishEdit(bool apply) {
    const auto kind = editing_;
    editing_ = Edit::none;
    if (apply && kind == Edit::bpm) controller_.setSectionBpm(editId_, editText_.getText().getIntValue());
    if (apply && (kind == Edit::add || kind == Edit::limits)) {
        const auto parts = juce::StringArray::fromTokens(editText_.getText(), "-", "");
        const long long first = parts.size() > 0 ? parts[0].getLargeIntValue() : 0;
        const long long last = parts.size() > 1 ? parts[1].getLargeIntValue() : first;
        const long long from = first - offset(), to = last - offset() + 1; // sin la entrada
        if (from > 0 && to > from) {
            if (kind == Edit::add) controller_.addSection(from, to);
            else controller_.moveSection(editId_, from, to);
        }
    }
    if (apply && kind == Edit::move) {
        const auto parts = juce::StringArray::fromTokens(editText_.getText(), ".:", "");
        const long long bar = parts.size() > 0 ? parts[0].getLargeIntValue() : 0;
        const int pulse = parts.size() > 1 ? parts[1].getIntValue() : 1;
        const auto& g = data_.grid;
        if (bar > offset() && pulse > 0 && !g.time.empty()) // los numeros son los de la regla que se ve
            controller_.moveBarFix(editId_, static_cast<int>(std::llround(g.time.barStart(bar - offset()) - g.leadBeats + g.firstBeat)) +
                                                pulse - 1);
    }
    for (juce::Component* c : {static_cast<juce::Component*>(&editLabel_), static_cast<juce::Component*>(&editText_),
                               static_cast<juce::Component*>(&editOk_), static_cast<juce::Component*>(&editCancel_)})
        c->setVisible(false);
    resized();
}

// --- Acordes ---

ChordsPane::ChordsPane(Controller& controller, Preferences& preferences) : controller_(controller), preferences_(preferences) {
    setTitle("Acordes");
    const auto button = [this](juce::TextButton& b, const char* text, const char* name, std::function<void()> click) {
        b.setButtonText(tx(text));
        b.setTitle(tx(name));
        b.setTooltip(tx(name));
        b.onClick = std::move(click);
        addAndMakeVisible(b);
    };
    const auto toggle = [this](const char* key, int fallback) {
        preferences_.set(key, preferences_.get(key, fallback) != 0 ? 0 : 1);
        setData(data_, result_);
        if (onNamingChanged) onNamingChanged();
    };
    button(names_, "Do Re Mi", "Nombres de las notas: Do-Re-Mi o C-D-E", [toggle] { toggle("latino", 1); });
    button(simple_, "Simples", "Acordes simplificados (solo mayor y menor)", [toggle] { toggle("simples", 0); });
    simple_.getProperties().set("check", true);
    button(mode_, "Acorde", "Mostrar cómo tocar el acorde o las notas que suenan", [toggle] { toggle("notas", 0); });
    const auto move = [this](int transpose, int capo) {
        controller_.setDisplayShift(data_.transpose + transpose, data_.capo + capo);
        data_ = controller_.snapshot();
        setData(data_, result_);
        if (onNamingChanged) onNamingChanged();
    };
    button(transposeDown_, "−", "Bajar un semitono (solo lo que se muestra)", [move] { move(-1, 0); });
    button(transposeUp_, "+", "Subir un semitono (solo lo que se muestra)", [move] { move(1, 0); });
    button(capoDown_, "−", "Cejilla un traste atrás", [move] { move(0, -1); });
    button(capoUp_, "+", "Cejilla un traste adelante", [move] { move(0, 1); });
    button(midi_, "MIDI…", "Exportar tempo, compás y acordes como archivo MIDI", [this] { if (onExportMidi) onExportMidi(); });
    button(sheet_, "Hoja…", "Exportar la hoja de acordes por compases (TXT)", [this] { if (onExportSheet) onExportSheet(); });
}

Naming ChordsPane::naming() const {
    const auto& h = data_.harmony;
    const int key = h && h->key >= 0 ? (h->key + data_.transpose + 120) % 12 : -1;
    return {preferences_.get("latino", 1) != 0, key, h && h->minor};
}

std::vector<pipo::Chord> ChordsPane::list() const {
    auto chords = viewChords(data_, result_);
    return preferences_.get("simples", 0) != 0 ? simplified(chords) : chords;
}

std::pair<int, int> ChordsPane::current() const {
    int now = -1, next = -1;
    for (std::size_t i = 0; i < chords_.size(); ++i) {
        if (time_ >= chords_[i].start && time_ < chords_[i].end) now = static_cast<int>(i);
        if (chords_[i].start > time_ && chords_[i].root >= 0 &&
            (now < 0 || chords_[i].root != chords_[static_cast<std::size_t>(now)].root ||
             chords_[i].quality != chords_[static_cast<std::size_t>(now)].quality)) {
            next = static_cast<int>(i);
            break;
        }
    }
    return {now, next};
}

void ChordsPane::setData(const Snapshot& snapshot, bool result) {
    data_ = snapshot;
    result_ = result;
    chords_ = list();
    names_.setButtonText(preferences_.get("latino", 1) != 0 ? "Do Re Mi" : "C D E");
    simple_.setToggleState(preferences_.get("simples", 0) != 0, juce::dontSendNotification);
    mode_.setButtonText(preferences_.get("notas", 0) != 0 ? "Notas" : "Acorde");
    const bool ready = data_.chords != nullptr;
    midi_.setEnabled(data_.analysis != nullptr);
    sheet_.setEnabled(ready && data_.analysis != nullptr);
    for (auto* b : {&names_, &simple_, &mode_, &transposeDown_, &transposeUp_, &capoDown_, &capoUp_}) b->setEnabled(ready);
    repaint();
}

void ChordsPane::setTime(double viewTime) {
    time_ = viewTime;
    const int now = current().first;
    std::vector<int> notes;
    if (preferences_.get("notas", 0) != 0 && data_.harmony) {
        const double source = result_ && data_.result ? data_.result->mapping.toSource(viewTime) : viewTime;
        const auto levels = data_.harmony->notesAt(source);
        for (int n = 0; n < 128; ++n)
            if (levels[static_cast<std::size_t>(n)] > 0.35f) notes.push_back(n + shift());
    }
    if (now != shownIndex_ || notes != shownNotes_) {
        shownIndex_ = now;
        shownNotes_ = notes;
        repaint();
    }
}

void ChordsPane::resized() {
    auto r = getLocalBounds();
    auto row = r.removeFromBottom(26);
    const auto left = [&row](juce::Component& c, int width, int gap) {
        c.setBounds(row.removeFromLeft(width));
        row.removeFromLeft(gap);
    };
    left(names_, 76, 4);
    left(simple_, 78, 4);
    left(mode_, 66, 10);
    row.removeFromLeft(80); // "Transporte"
    left(transposeDown_, 26, 2);
    left(transposeUp_, 26, 8);
    row.removeFromLeft(62); // "Cejilla"
    left(capoDown_, 26, 2);
    left(capoUp_, 26, 0);
    sheet_.setBounds(row.removeFromRight(64));
    row.removeFromRight(4);
    midi_.setBounds(row.removeFromRight(64));
}

void ChordsPane::paint(juce::Graphics& g) {
    auto r = getLocalBounds().toFloat();
    const auto row = r.removeFromBottom(26);
    g.setFont(uiFont(12.0f));
    g.setColour(colour::dim);
    const auto number = [](int v) { return v > 0 ? "+" + juce::String(v) : juce::String(v); };
    g.drawText("Transp. " + number(data_.transpose), capoDown_.isVisible() ? transposeDown_.getX() - 80 : 0, static_cast<int>(row.getY()),
               76, 26, juce::Justification::centredRight);
    g.drawText("Cejilla " + juce::String(data_.capo), capoDown_.getX() - 62, static_cast<int>(row.getY()), 58, 26,
               juce::Justification::centredRight);
    r.removeFromBottom(6);
    if (!data_.chords) {
        g.drawText(data_.harmonyBusy || data_.busy == JobKind::load || data_.busy == JobKind::analyse
                       ? tx("Buscando acordes…") : tx("Abre una canción para ver sus acordes."), r,
                   juce::Justification::centred);
        return;
    }
    const auto names = naming();
    const auto [now, next] = current();
    auto info = r.removeFromLeft(150);
    r.removeFromLeft(10);
    const pipo::Chord* chord = now >= 0 && chords_[static_cast<std::size_t>(now)].root >= 0 ? &chords_[static_cast<std::size_t>(now)] : nullptr;
    g.setColour(colour::text);
    g.setFont(uiFont(34.0f, true));
    g.drawText(chord ? names.chord(*chord, data_.transpose) : tx("–"), info.removeFromTop(40), juce::Justification::centredLeft);
    g.setFont(uiFont(13.0f));
    g.setColour(colour::dim);
    g.drawText(next >= 0 ? "Sigue " + names.chord(chords_[static_cast<std::size_t>(next)], data_.transpose) : juce::String(),
               info.removeFromTop(18), juce::Justification::centredLeft);
    const auto& h = data_.harmony;
    if (h && h->key >= 0) {
        const int key = (h->key + data_.transpose + 120) % 12;
        g.setColour(colour::text);
        g.drawFittedText("Tono: " + names.key(key, h->minor), info.removeFromTop(19).toNearestInt(), juce::Justification::centredLeft, 1);
        g.setColour(colour::dim);
        g.setFont(uiFont(11.5f));
        const auto note = h->relativeClose ? tx("o quizá ") + names.key(pipo::relativeKey(key, h->minor), !h->minor)
                          : h->keyConfidence < 0.3 ? tx("poco seguro") : tx("bastante seguro");
        g.drawFittedText(note, info.removeFromTop(30).toNearestInt(), juce::Justification::topLeft, 2);
    }
    // Guitarra y piano: lo que se digita (con la cejilla puesta).
    std::vector<int> lit = shownNotes_;
    const bool notes = preferences_.get("notas", 0) != 0;
    pipo::Chord fingered;
    if (!notes && chord) {
        fingered = *chord;
        fingered.root = (chord->root + shift() + 120) % 12;
        for (int i : chordIntervals(fingered.quality)) lit.push_back(48 + fingered.root + i);
    }
    const Naming shapeNames = names;
    auto guitar = r.removeFromLeft(r.getWidth() * 0.5f - 5);
    r.removeFromLeft(10);
    paintGuitar(g, guitar, !notes && chord ? &fingered : nullptr, lit, shapeNames);
    paintPiano(g, r, lit, shapeNames);
}

void ChordsPane::paintGuitar(juce::Graphics& g, juce::Rectangle<float> area, const pipo::Chord* chord,
                             const std::vector<int>& lit, const Naming& names) const {
    constexpr int last = 12;
    const float left = area.getX() + 24, fw = (area.getRight() - left - 4) / last, gap = (area.getHeight() - 26) / 5;
    const auto y = [&](int string) { return area.getY() + 8 + (5 - string) * gap; }; // cuerda 1 arriba, como en tablatura
    const auto fx = [&](int fret) { return left + fret * fw; };
    g.setColour(colour::ink.withAlpha(colour::dark ? 0.06f : 0.04f));
    g.fillRect(left, y(5) - 5, fw * last, gap * 5 + 10);
    g.setFont(uiFont(10.0f));
    for (int f : {3, 5, 7, 9, 12}) {
        g.setColour(colour::dim);
        g.drawText(juce::String(f), juce::Rectangle<float>(fx(f) - fw, area.getBottom() - 12, fw, 12), juce::Justification::centred);
    }
    for (int f = 0; f <= last; ++f) {
        g.setColour(f == 0 ? colour::text : colour::line);
        g.fillRect(fx(f) - (f == 0 ? 1.5f : 0.5f), y(5) - 5, f == 0 ? 3.0f : 1.0f, gap * 5 + 10);
    }
    g.setColour(colour::dim.withAlpha(0.7f));
    for (int s = 0; s < 6; ++s) g.fillRect(left, y(s) - 0.5f, fw * last, s < 3 ? 1.5f : 1.0f);
    const float radius = juce::jlimit(5.0f, 7.5f, gap * 0.55f);
    const auto dot = [&](int string, int fret, const juce::String& text) {
        const float x = fret == 0 ? left - 12 : fx(fret) - fw / 2;
        g.setColour(colour::gold);
        g.fillEllipse(x - radius, y(string) - radius, radius * 2, radius * 2);
        g.setColour(colour::onGold);
        g.setFont(uiFont(text.length() > 2 ? 7.5f : 9.5f, true));
        g.drawText(text, juce::Rectangle<float>(x - 10, y(string) - 7, 20, 14), juce::Justification::centred, false);
    };
    if (chord != nullptr) {
        const GuitarShape shape(chord->root, chord->quality);
        for (int s = 0; s < 6; ++s) {
            const auto i = static_cast<std::size_t>(s);
            if (shape.frets[i] >= 0 && shape.frets[i] <= last)
                dot(s, shape.frets[i], shape.fingers[i] > 0 ? juce::String(shape.fingers[i]) : juce::String());
            else {
                g.setColour(colour::dim);
                g.setFont(uiFont(13.0f));
                g.drawText(tx("×"), juce::Rectangle<float>(left - 19, y(s) - 7, 14, 14), juce::Justification::centred, false);
            }
        }
    } else {
        for (int s = 0; s < 6; ++s)
            for (int f = 0; f <= last; ++f) {
                const int note = GuitarShape::kTuning[static_cast<std::size_t>(s)] + f;
                if (std::find(lit.begin(), lit.end(), note) != lit.end()) dot(s, f, names.note(note));
            }
    }
}

void ChordsPane::paintPiano(juce::Graphics& g, juce::Rectangle<float> area, const std::vector<int>& lit,
                            const Naming& names) const {
    constexpr int low = 48, high = 83;
    const auto black = [](int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; };
    std::vector<int> on;
    for (int n : lit) {
        while (n < low) n += 12;
        while (n > high) n -= 12;
        on.push_back(n);
    }
    const auto isOn = [&](int n) { return std::find(on.begin(), on.end(), n) != on.end(); };
    int whites = 0;
    for (int n = low; n <= high; ++n) whites += !black(n);
    const float w = area.getWidth() / whites;
    const auto label = [&](int n, float x, float y) {
        g.setColour(colour::onGold);
        const auto text = names.note(n);
        g.setFont(uiFont(text.length() > 2 ? 7.0f : 9.0f, true));
        g.drawText(text, juce::Rectangle<float>(x - 10, y, 20, 12), juce::Justification::centred, false);
    };
    int i = 0;
    for (int n = low; n <= high; ++n) {
        if (black(n)) continue;
        const juce::Rectangle<float> key(area.getX() + i++ * w + 0.5f, area.getY() + 2, w - 1, area.getHeight() - 4);
        g.setColour(isOn(n) ? colour::gold : juce::Colour(colour::dark ? 0xffd8d8dc : 0xffffffff));
        g.fillRoundedRectangle(key, 3);
        g.setColour(colour::line);
        g.drawRoundedRectangle(key, 3, 1);
        if (isOn(n)) label(n, key.getCentreX(), key.getBottom() - 14);
    }
    i = 0;
    for (int n = low; n <= high; ++n) {
        if (!black(n)) {
            ++i;
            continue;
        }
        const juce::Rectangle<float> key(area.getX() + i * w - w * 0.32f, area.getY() + 2, w * 0.64f, area.getHeight() * 0.6f);
        g.setColour(isOn(n) ? colour::gold : juce::Colour(0xff26262b));
        g.fillRoundedRectangle(key, 2);
        if (isOn(n)) label(n, key.getCentreX(), key.getBottom() - 13);
    }
}

// --- Panel ---

BottomPanel::BottomPanel(Controller& controller, Preferences& preferences)
    : controller_(controller), preferences_(preferences), review_(controller), chords_(controller, preferences), lyrics_(controller) {
    const auto button = [this](juce::TextButton& b, const char* text, const char* name, std::function<void()> click) {
        b.setButtonText(tx(text));
        b.setTitle(tx(name));
        b.setTooltip(tx(name));
        b.onClick = std::move(click);
        addAndMakeVisible(b);
    };
    button(reviewTab_, "Revisar", "Lo que conviene comprobar", [this] { show(PanelTab::review); });
    button(chordsTab_, "Acordes", "Pestaña de acordes", [this] { show(PanelTab::chords); });
    button(lyricsTab_, "Letra", "Pestaña de la letra", [this] { show(PanelTab::lyrics); });
    button(fold_, "Mostrar", "Mostrar u ocultar el panel inferior", [this] { setOpen(!isOpen()); });
    addChildComponent(review_);
    addChildComponent(chords_);
    addChildComponent(lyrics_);
    updateTabs();
}

void BottomPanel::setOpen(bool open) {
    preferences_.set("panelAbierto", open ? 1 : 0);
    updateTabs();
    if (onLayoutChanged) onLayoutChanged();
}

void BottomPanel::show(PanelTab tab) {
    preferences_.set("vista", static_cast<int>(tab));
    setOpen(true);
}

void BottomPanel::updateTabs() {
    const auto now = tab();
    const bool open = isOpen();
    reviewTab_.setToggleState(open && now == PanelTab::review, juce::dontSendNotification);
    chordsTab_.setToggleState(open && now == PanelTab::chords, juce::dontSendNotification);
    lyricsTab_.setToggleState(open && now == PanelTab::lyrics, juce::dontSendNotification);
    review_.setVisible(open && now == PanelTab::review);
    chords_.setVisible(open && now == PanelTab::chords);
    lyrics_.setVisible(open && now == PanelTab::lyrics);
    fold_.setButtonText(open ? "Ocultar" : "Mostrar");
    resized();
    repaint();
}

void BottomPanel::setData(const Snapshot& snapshot, bool result) {
    review_.setData(snapshot);
    chords_.setData(snapshot, result);
    lyrics_.setData(snapshot, result);
    const auto count = std::count_if(review_.items().begin(), review_.items().end(), [](const ReviewItem& i) { return i.pending(); });
    reviewTab_.setButtonText(count == 0 ? juce::String("Revisar") : "Revisar (" + juce::String(static_cast<int>(count)) + ")");
    tick();
    updateTabs();
}

void BottomPanel::tick() {
    lyrics_.tick();
    const auto data = controller_.snapshot().lyricsJob;
    const bool busy = data != LyricsJob::none && data != LyricsJob::waiting;
    lyricsTab_.setButtonText(busy ? "Letra (" + juce::String(juce::roundToInt(controller_.lyricsProgress() * 100)) + " %)"
                                  : juce::String("Letra"));
}

void BottomPanel::paint(juce::Graphics& g) {
    if (!isOpen()) return;
    g.setColour(colour::content);
    g.fillPath(squircle(getLocalBounds().toFloat().withTrimmedTop(kTabs), 10.0f));
}

void BottomPanel::resized() {
    auto r = getLocalBounds();
    auto tabs = r.removeFromTop(kTabs - 2);
    for (auto* b : {&reviewTab_, &chordsTab_, &lyricsTab_}) {
        b->setBounds(tabs.removeFromLeft(juce::jmin(130, (getWidth() - 100) / 3)));
        tabs.removeFromLeft(3);
    }
    fold_.setBounds(tabs.removeFromRight(80));
    r.removeFromTop(2);
    const auto content = r.reduced(8, 5);
    review_.setBounds(content);
    chords_.setBounds(content);
    lyrics_.setBounds(content);
}

} // namespace pipoapp
