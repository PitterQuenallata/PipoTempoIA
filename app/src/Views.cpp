#include "Views.h"

#include <cmath>

#include "Text.h"
#include "Theme.h"

namespace pipoapp {
namespace {

constexpr float kHandleW = 28.0f, kHandleH = 26.0f; // zona de agarre de un "1"
constexpr float kHit = 6.0f;

void warningIcon(juce::Graphics& g, float x, float y) {
    juce::Path p;
    p.addTriangle(x + 6, y, x + 12, y + 11, x, y + 11);
    g.setColour(colour::doubt);
    g.fillPath(p);
    g.setColour(colour::onGold);
    g.fillRect(x + 5.2f, y + 3.5f, 1.6f, 4.0f);
    g.fillRect(x + 5.2f, y + 8.5f, 1.6f, 1.6f);
}

} // namespace

double ViewModel::duration() const {
    if (result && data.result) return data.result->audio->duration();
    return data.song ? data.song->audio->duration() : 1.0;
}

double ViewModel::beatAt(double time) const {
    if (result) return data.result->grid.beat(time);
    return data.beats->analysis.map.beatAt(time);
}

double ViewModel::timeAt(double beat) const {
    if (result) return data.result->grid.seconds(beat);
    return data.beats->analysis.map.timeAt(beat);
}

int ViewModel::beatsPerBar() const { return juce::jmax(1, result ? data.result->plan.beatsPerBar : data.grid.beatsPerBar); }

pipo::TimeGrid ViewModel::grid() const {
    if (result && data.result) return data.result->grid;
    if (!data.grid.time.empty()) return data.grid.time;
    return pipo::TimeGrid::constant(120, juce::jmax(1, data.grid.beatsPerBar));
}

bool ViewModel::isDownbeat(double beat) const {
    const double at = std::round(outputBeat(beat));
    return std::abs(grid().barAt(at).start - at) < 0.5;
}

long long ViewModel::barNumber(double beat) const {
    if (result) return data.result->grid.barAt(beat + 1.0e-2).number;
    return barNumberAt(data, data.beats->analysis.map.timeAt(beat));
}

double ViewModel::unitBeats(GridKind kind) const {
    switch (kind) {
        case GridKind::bar: return beatsPerBar();
        case GridKind::eighth: return dotted() ? 1.0 / 3.0 : 0.5;
        case GridKind::sixteenth: return dotted() ? 1.0 / 6.0 : 0.25;
        case GridKind::triplet: return 1.0 / 3.0;
        case GridKind::quarter: break;
    }
    return 1.0;
}

double ViewModel::snapBeat(double beat, GridKind kind) const {
    const double out = outputBeat(beat), shift = beat - out;
    const auto bar = grid().barAt(out);
    const double unit = kind == GridKind::bar ? bar.beats : unitBeats(kind);
    return bar.start + std::round((out - bar.start) / unit) * unit + shift;
}

double ViewModel::floorBeat(double beat, GridKind kind) const {
    const double out = outputBeat(beat), shift = beat - out;
    const auto bar = grid().barAt(out);
    const double unit = kind == GridKind::bar ? bar.beats : unitBeats(kind);
    return bar.start + std::floor((out - bar.start) / unit + 1e-6) * unit + shift;
}

double ViewModel::toView(double sourceTime) const {
    return result && data.result ? data.result->mapping.toResult(sourceTime) : sourceTime;
}

double ViewModel::toSource(double viewTime) const {
    return result && data.result ? data.result->mapping.toSource(viewTime) : viewTime;
}

void ChordLane::setData(const ViewModel& model, bool latin, bool simple) {
    model_ = model;
    latin_ = latin;
    chords_ = viewChords(model.data, model.result);
    if (simple) chords_ = simplified(chords_);
    now_ = at(time_);
    repaint();
}

int ChordLane::at(double time) const {
    for (std::size_t i = 0; i < chords_.size(); ++i)
        if (time >= chords_[i].start && time < chords_[i].end) return static_cast<int>(i);
    return -1;
}

void ChordLane::setTime(double viewTime) {
    time_ = viewTime;
    if (const int now = at(viewTime); now != now_) {
        now_ = now;
        repaint();
    }
}

void ChordLane::paint(juce::Graphics& g) {
    g.setColour(colour::content);
    g.fillPath(squircle(getLocalBounds().toFloat(), 6.0f));
    if (!model_.hasSong()) return;
    g.setFont(uiFont(12.0f, true));
    if (chords_.empty()) {
        g.setColour(colour::dim);
        g.drawText(model_.data.harmonyBusy ? tx("Buscando acordes…") : tx("Sin acordes"), getLocalBounds().reduced(8, 0),
                   juce::Justification::centredLeft);
        return;
    }
    const auto& h = model_.data.harmony;
    const int key = h && h->key >= 0 ? (h->key + model_.data.transpose + 120) % 12 : -1;
    const Naming names(latin_, key, h && h->minor);
    const int width = getWidth();
    for (std::size_t i = 0; i < chords_.size(); ++i) {
        const auto& c = chords_[i];
        const float a = axis_.x(c.start, width), b = axis_.x(c.end, width);
        if (b <= 0 || a >= static_cast<float>(width) || c.root < 0) continue;
        const juce::Rectangle<float> box(a + 0.5f, 1.0f, juce::jmax(1.0f, b - a - 1), static_cast<float>(getHeight()) - 2);
        const bool on = static_cast<int>(i) == now_;
        g.setColour(on ? colour::gold : colour::ink.withAlpha(0.09f));
        g.fillRoundedRectangle(box, 4);
        g.setColour(on ? colour::onGold : colour::text);
        const auto text = names.chord(c, model_.data.transpose);
        const float left = juce::jmax(a, 0.0f) + 4;
        if (left + juce::GlyphArrangement::getStringWidth(uiFont(12.0f, true), text) < juce::jmin(b, static_cast<float>(width)))
            g.drawText(text, juce::Rectangle<float>(left, 0, 80, static_cast<float>(getHeight())), juce::Justification::centredLeft, false);
    }
}

void ChordLane::mouseDown(const juce::MouseEvent& e) {
    const int i = at(axis_.time(e.position.x, getWidth()));
    if (i >= 0 && onSeek) onSeek(chords_[static_cast<std::size_t>(i)].start + 0.001);
}

void LyricLane::setData(const ViewModel& model) {
    lyrics_ = model.data.lyrics;
    lines_ = viewLyrics(model.data, model.result);
    now_ = word_ = -1;
    setTime(time_);
    repaint();
}

void LyricLane::setTime(double viewTime) {
    time_ = viewTime;
    const int now = viewLineAt(lines_, viewTime);
    int word = -1;
    if (now >= 0)
        for (const auto& w : lines_[static_cast<std::size_t>(now)].words)
            if (viewTime >= w.start) word = w.word;
    if (now != now_ || word != word_) {
        now_ = now;
        word_ = word;
        repaint();
    }
}

// Con sitio, cada palabra en su instante; si no, la linea entera recortada.
void LyricLane::paint(juce::Graphics& g) {
    g.setColour(colour::content);
    g.fillPath(squircle(getLocalBounds().toFloat(), 6.0f));
    if (!lyrics_) return;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    const auto font = uiFont(12.0f);
    g.setFont(font);
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        const auto& place = lines_[i];
        const float a = axis_.x(place.start, width), b = axis_.x(place.end, width);
        if (b <= 0 || a >= static_cast<float>(width)) continue;
        const auto& line = lyrics_->lines[static_cast<std::size_t>(place.line)];
        const bool on = static_cast<int>(i) == now_;
        // La caja llega hasta la linea siguiente, para que quepa mas texto.
        float right = b;
        if (i + 1 < lines_.size()) right = juce::jmax(b, axis_.x(lines_[i + 1].start, width) - 2);
        const juce::Rectangle<float> box(a + 0.5f, 1.0f, juce::jmax(1.0f, right - a - 1), height - 2);
        g.setColour(colour::ink.withAlpha(on ? 0.16f : 0.07f));
        g.fillRoundedRectangle(box, 4);
        if (on) {
            g.setColour(colour::accentLine);
            g.drawRoundedRectangle(box, 4, 1.2f);
        }
        if (box.getWidth() < 26) continue; // demasiado estrecha para leer nada
        const juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(box.toNearestInt());
        bool fits = !place.words.empty() && place.words.size() == line.words.size();
        float taken = 0;
        for (const auto& w : place.words) {
            const float x = axis_.x(w.start, width);
            if (x + 2 < taken) fits = false;
            taken = x + juce::GlyphArrangement::getStringWidth(font, line.words[static_cast<std::size_t>(w.word)].text) + 5;
        }
        if (taken > box.getRight()) fits = false;
        if (fits) {
            for (const auto& w : place.words) {
                const auto& text = line.words[static_cast<std::size_t>(w.word)].text;
                const float x = axis_.x(w.start, width), size = juce::GlyphArrangement::getStringWidth(font, text);
                const bool now = on && w.word == word_;
                if (now) {
                    g.setColour(colour::gold);
                    g.fillRoundedRectangle(x, 2.0f, size + 4, height - 4, 3);
                }
                g.setColour(now ? colour::onGold : colour::text);
                g.drawText(text, juce::Rectangle<float>(x + 2, 0, size + 4, height), juce::Justification::centredLeft, false);
            }
        } else {
            juce::String text;
            for (const auto& w : place.words) text << line.words[static_cast<std::size_t>(w.word)].text << " ";
            if (place.words.empty()) text = line.text();
            g.setColour(colour::text);
            const float left = juce::jmax(a, 0.0f) + 4;
            g.drawText(text.trim(), juce::Rectangle<float>(left, 0, juce::jmax(1.0f, box.getRight() - left - 2), height),
                       juce::Justification::centredLeft, true);
        }
    }
}

void LyricLane::mouseDown(const juce::MouseEvent& e) {
    const int i = viewLineAt(lines_, axis_.time(e.position.x, getWidth()));
    if (i >= 0 && onSeek) onSeek(lines_[static_cast<std::size_t>(i)].start + 0.001);
}

WaveformView::WaveformView(TimeAxis& axis) : axis_(axis) {
    setWantsKeyboardFocus(true);
    content_.draw = [this](juce::Graphics& g) { paintContent(g); };
    overlay_.draw = [this](juce::Graphics& g) { paintOverlay(g); };
    content_.setInterceptsMouseClicks(false, false);
    overlay_.setInterceptsMouseClicks(false, false);
    content_.setBufferedToImage(true); // la onda solo se redibuja al cambiar datos o zoom
    addAndMakeVisible(content_);
    addAndMakeVisible(overlay_);
    setTitle("Forma de onda");
    setDescription(tx("Flechas: mover el cursor o el marcador elegido. Coma y punto: marcador anterior y siguiente. "
                      "Suprimir: borrar. 1: es el tiempo 1. Coma y punto: elegir compás (con Mayús, ampliar). "
                      "Alt con flechas: mover el borde de la sección. Q: alinear donde está el cursor. "
                      "Mayús + F10: opciones. Más y menos: acercar y alejar."));
}

void WaveformView::resized() {
    content_.setBounds(getLocalBounds());
    overlay_.setBounds(getLocalBounds());
}

void WaveformView::setModel(const ViewModel& model) {
    const bool otherResult = model.data.result != model_.data.result;
    // Un cambio ajeno (los acordes que llegan) no debe cortar un arrastre a medias.
    const bool sameBars = model.result == model_.result && model.data.barLines.size() == model_.data.barLines.size() &&
                          std::equal(model.data.barLines.begin(), model.data.barLines.end(), model_.data.barLines.begin(),
                                     [](const BarLine& a, const BarLine& b) { return a.time == b.time && a.beat == b.beat; });
    model_ = model;
    dragging_ = false;
    dragIndex_ = -1;
    if (!sameBars) {
        barDrag_ = barClick_ = -1;
        barMoved_ = false;
    }
    hoverHit_.reset();
    pulling_ = pullMoved_ = edgeMoved_ = false;
    edge_ = Zone::none;
    const int lines = static_cast<int>(model_.data.barLines.size());
    if (selectedBar_ >= lines) selectedBar_ = -1;
    if (hoverBar_ >= lines) hoverBar_ = -1;
    if (otherResult && model_.data.result && hasSelection()) {
        const double end = model_.data.result->audio->duration() * model_.data.result->plan.targetBpm / 60.0;
        selectionTo_ = juce::jmin(selectionTo_, end);
        if (selectionTo_ <= selectionFrom_) selectionFrom_ = selectionTo_ = 0;
    }
    if (!model_.data.song) barsFrom_ = barsTo_ = 0;
    if (!model_.data.song) selectionFrom_ = selectionTo_ = 0, selectedTime_ = -1;
    content_.repaint();
    overlay_.repaint();
}

void WaveformView::axisChanged() {
    playheadX_ = axis_.x(playhead_, getWidth());
    content_.repaint();
    overlay_.repaint();
}

void WaveformView::setPlayhead(double viewTime) {
    playhead_ = viewTime;
    const float x = axis_.x(playhead_, getWidth());
    if (std::abs(x - playheadX_) < 0.25f) return;
    overlay_.repaint(static_cast<int>(playheadX_) - 3, 0, 7, getHeight());
    overlay_.repaint(static_cast<int>(x) - 3, 0, 7, getHeight());
    playheadX_ = x;
}

void WaveformView::setGrid(GridKind kind) {
    grid_ = kind;
    content_.repaint();
}

int WaveformView::selectedMarker() const {
    if (model_.result || !model_.hasGrid() || selectedTime_ < 0) return -1;
    const int i = model_.data.beats->indexNear(selectedTime_);
    return i >= 0 && std::abs(model_.data.beats->analysis.map.beatTimes()[static_cast<std::size_t>(i)] - selectedTime_) < 0.03 ? i : -1;
}

void WaveformView::selectMarker(int index) {
    selectedTime_ = -1;
    if (model_.hasGrid() && !model_.result && index >= 0 &&
        index < static_cast<int>(model_.data.beats->analysis.map.beatTimes().size()))
        selectedTime_ = model_.data.beats->analysis.map.beatTimes()[static_cast<std::size_t>(index)];
    content_.repaint();
    changedSelection();
}

void WaveformView::select(double fromBeat, double toBeat) {
    selectionFrom_ = juce::jmax(0.0, juce::jmin(fromBeat, toBeat));
    selectionTo_ = juce::jmax(0.0, juce::jmax(fromBeat, toBeat));
    changedSelection();
}

void WaveformView::changedSelection() {
    overlay_.repaint();
    if (onSelectionChanged) onSelectionChanged();
}

bool WaveformView::markersVisible() const {
    if (!showBeats_ || model_.result || !model_.hasGrid()) return false;
    const double beats = model_.beatAt(axis_.start + axis_.length) - model_.beatAt(axis_.start);
    return beats > 0 && getWidth() / beats >= 9.0;
}

int WaveformView::markerAt(juce::Point<float> p) const {
    if (!markersVisible()) return -1;
    const int i = model_.data.beats->indexNear(axis_.time(p.x, getWidth()));
    if (i < 0) return -1;
    const double t = model_.data.beats->analysis.map.beatTimes()[static_cast<std::size_t>(i)];
    return std::abs(axis_.x(t, getWidth()) - p.x) <= kHit && t >= 0 ? i : -1;
}

double WaveformView::dragTimeAt(float x) const {
    double t = juce::jlimit(0.0, model_.duration(), axis_.time(x, getWidth()));
    if (magnet_ && snapToOnset) t = snapToOnset(t, juce::jmin(0.06, 9.0 * axis_.length / juce::jmax(1, getWidth())));
    return t;
}

void WaveformView::previewDrag(int index, double time) {
    dragging_ = true;
    dragIndex_ = index;
    dragTime_ = time;
    overlay_.repaint();
}

// --- Dibujo ---

void WaveformView::paintContent(juce::Graphics& g) {
    g.setColour(colour::content);
    g.fillPath(squircle(getLocalBounds().toFloat(), 10.0f));
    if (!model_.hasSong()) return;
    paintGrid(g);
    paintDoubts(g);
    paintWave(g);
    paintMarkers(g);
    paintBarTags(g);
    paintLane(g);
    paintHandles(g);
    g.setColour(colour::dim);
    g.setFont(uiFont(11.5f));
    g.drawText(clockText(axis_.start), 6, getHeight() - 17, 50, 14, juce::Justification::bottomLeft);
    g.drawText(clockText(axis_.start + axis_.length), getWidth() - 56, getHeight() - 17, 50, 14, juce::Justification::bottomRight);
}

// Detras de la onda: compases fuertes, pulsos medios, subdivisiones tenues.
void WaveformView::paintGrid(juce::Graphics& g) {
    if (!model_.hasGrid()) return;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    const double first = std::floor(model_.beatAt(axis_.start)), last = model_.beatAt(axis_.start + axis_.length);
    if (!(last > first)) return;
    const double pixels = width / juce::jmax(1e-6, last - model_.beatAt(axis_.start)); // por beat
    const int size = model_.beatsPerBar();
    int every = 1; // dibujar cada N compases cuando no caben
    while (pixels * size * every < 8) every *= 2;
    const int parts = grid_ == GridKind::eighth ? 2 : grid_ == GridKind::sixteenth ? 4 : grid_ == GridKind::triplet ? 3 : 1;
    const bool drawBeats = grid_ != GridKind::bar && pixels >= 7;
    const bool drawParts = parts > 1 && pixels / parts >= 9;
    const int handles = handleStep();
    for (double b = first; b <= last; b += 1) {
        const float x = axis_.x(model_.timeAt(b), width);
        if (drawParts) {
            g.setColour(colour::ink.withAlpha(colour::dark ? 0.09f : 0.07f));
            for (int k = 1; k < parts; ++k)
                g.fillRect(axis_.x(model_.timeAt(b + static_cast<double>(k) / parts), width), static_cast<float>(kRuler), 1.0f, height - kRuler);
        }
        if (!model_.isDownbeat(b)) {
            if (drawBeats) {
                g.setColour(colour::ink.withAlpha(colour::dark ? 0.18f : 0.15f));
                g.fillRect(x, static_cast<float>(kRuler), 1.0f, height - kRuler);
            }
            continue;
        }
        const auto number = model_.barNumber(b);
        if (((number - 1) % every + every) % every != 0) continue;
        // De lejos solo destacan los compases que tienen tirador.
        const bool strong = ((number - 1) % handles + handles) % handles == 0;
        g.setColour(colour::accentLine.withAlpha(strong ? (colour::dark ? 0.85f : 0.8f) : 0.3f)); // tiempo 1
        g.fillRect(x - 0.5f, static_cast<float>(kRuler) - 6, 2.0f, height - kRuler + 6);
    }
}

// --- Tiradores de compas ---

double WaveformView::lineView(int line) const { return model_.toView(model_.data.barLines[static_cast<std::size_t>(line)].time); }

long long WaveformView::lineNumber(int line) const {
    return model_.barNumber(std::round(model_.beatAt(lineView(line))));
}

int WaveformView::handleStep() const {
    const auto& lines = model_.data.barLines;
    if (lines.size() < 2) return 1;
    const double bar = (lines.back().time - lines.front().time) / static_cast<double>(lines.size() - 1);
    const double pixels = bar / juce::jmax(1e-6, axis_.length) * getWidth();
    int every = 1;
    while (pixels * every < kHandleW + 6 && every < 1024) every *= 2;
    return every;
}

juce::Rectangle<float> WaveformView::barHandle(int line) const {
    if (!model_.hasGrid() || line < 0 || line >= static_cast<int>(model_.data.barLines.size())) return {};
    const int every = handleStep();
    const auto& bar = model_.data.barLines[static_cast<std::size_t>(line)];
    // Lo movido a mano se ve siempre.
    if (!bar.pinned && every > 1 && ((lineNumber(line) - 1) % every + every) % every != 0) return {};
    const float x = axis_.x(lineView(line), getWidth());
    if (x < -kHandleW / 2 || x > static_cast<float>(getWidth()) + kHandleW / 2) return {};
    // El de un borde se mete dentro, para que se lea entero.
    const float inside = juce::jlimit(0.0f, juce::jmax(0.0f, static_cast<float>(getWidth()) - kHandleW), x - kHandleW / 2);
    return {inside, 2.0f, kHandleW, kHandleH};
}

int WaveformView::barHandleAt(juce::Point<float> p) const {
    if (!model_.hasGrid() || p.y > kHandleH + 6) return -1;
    int best = -1;
    float distance = 1e9f;
    for (int i = 0; i < static_cast<int>(model_.data.barLines.size()); ++i) {
        const auto box = barHandle(i);
        if (box.isEmpty() || !box.expanded(1, 4).contains(p)) continue;
        if (const float d = std::abs(box.getCentreX() - p.x); d < distance) distance = d, best = i;
    }
    return best;
}

int WaveformView::barLineAt(juce::Point<float> p) const {
    if (!model_.hasGrid() || p.y <= kHandleH + 6 || markerAt(p) >= 0) return -1;
    for (int i = 0; i < static_cast<int>(model_.data.barLines.size()); ++i)
        if (!barHandle(i).isEmpty() && std::abs(axis_.x(lineView(i), getWidth()) - p.x) <= 3.0f) return i;
    return -1;
}

int WaveformView::barContaining(double viewTime) const {
    int found = -1;
    for (int i = 0; i < static_cast<int>(model_.data.barLines.size()); ++i)
        if (lineView(i) <= viewTime) found = i;
    return found >= 0 || model_.data.barLines.empty() ? found : 0;
}

void WaveformView::drawHandle(juce::Graphics& g, float x, long long number, bool active, bool pinned) const {
    const juce::Rectangle<float> box(x - 12.0f, 3.0f, 24.0f, 23.0f);
    const auto path = squircle(box, 6.0f);
    g.setColour(active ? colour::gold : colour::panel);
    g.fillPath(path);
    g.setColour(colour::accentLine);
    g.strokePath(path, juce::PathStrokeType(active ? 2.0f : 1.4f));
    g.setColour(active ? colour::onGold : colour::text);
    g.setFont(uiFont(number > 99 ? 11.0f : 13.0f, true));
    g.drawText(juce::String(number), box, juce::Justification::centred, false);
    if (pinned) { // chincheta: movido a mano
        g.setColour(colour::accentLine);
        g.fillEllipse(x + 6.0f, 0.0f, 9.0f, 9.0f);
        g.fillRect(x + 9.8f, 8.0f, 1.6f, 6.0f);
        g.setColour(colour::onGold);
        g.fillEllipse(x + 9.0f, 3.0f, 3.0f, 3.0f);
    }
}

void WaveformView::paintHandles(juce::Graphics& g) {
    if (!model_.hasGrid()) return;
    const auto& lines = model_.data.barLines;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        const auto box = barHandle(i);
        if (!box.isEmpty()) drawHandle(g, box.getCentreX(), lineNumber(i), false, lines[static_cast<std::size_t>(i)].pinned);
    }
    // Lo marcado a mano: un solo corchete por pasaje, sin una chincheta en cada compas.
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!lines[i].tapped || (i > 0 && lines[i - 1].tapped)) continue;
        std::size_t last = i;
        while (last + 1 < lines.size() && lines[last + 1].tapped) ++last;
        const float x0 = axis_.x(model_.toView(lines[i].time), getWidth()),
                    x1 = axis_.x(model_.toView(lines[last].time), getWidth());
        g.setColour(colour::accentLine);
        g.fillRect(x0, static_cast<float>(kTop) - 2, juce::jmax(2.0f, x1 - x0), 3.0f);
        g.setColour(colour::content);
        g.fillRect(x0 + 16, static_cast<float>(kTop) + 4, 52.0f, 14.0f);
        g.setColour(colour::text);
        g.setFont(uiFont(11.5f));
        g.drawText(tx("a mano"), juce::Rectangle<float>(x0 + 18, static_cast<float>(kTop) + 4, 50, 14),
                   juce::Justification::centredLeft, false);
    }
}

double WaveformView::barDragTime(float x, bool free) const {
    double time = model_.toSource(juce::jlimit(0.0, model_.duration(), axis_.time(x, getWidth())));
    if (!free && magnet_ && magnetBar) {
        const double pixel = axis_.length / juce::jmax(1, getWidth());
        time = magnetBar(time, juce::jlimit(0.07, 0.22, 14 * pixel));
    }
    return juce::jlimit(barRange_.first, juce::jmax(barRange_.first, barRange_.second), time);
}

void WaveformView::previewBarDrag(int line, double sourceTime) {
    if (line < 0) { // dejar de arrastrar sin cambiar nada
        barDrag_ = barClick_ = -1;
        barMoved_ = false;
        overlay_.repaint();
        return;
    }
    if (line >= static_cast<int>(model_.data.barLines.size())) return;
    barDrag_ = line;
    barMoved_ = true;
    barDragTo_ = sourceTime;
    overlay_.repaint();
}

// Mientras se arrastra: los golpes fuertes cercanos y como quedarian los dos compases de al lado.
void WaveformView::paintBarDrag(juce::Graphics& g) {
    const auto& lines = model_.data.barLines;
    if (barDrag_ < 0 || !barMoved_ || barDrag_ >= static_cast<int>(lines.size())) return;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    const int size = model_.beatsPerBar();
    const double now = lines[static_cast<std::size_t>(barDrag_)].time, to = barDragTo_;
    const double before = barDrag_ > 0 ? lines[static_cast<std::size_t>(barDrag_ - 1)].time : now;
    const double after = barDrag_ + 1 < static_cast<int>(lines.size()) ? lines[static_cast<std::size_t>(barDrag_ + 1)].time : now;
    const float x = axis_.x(model_.toView(to), width);
    // La linea de antes, apagada.
    g.setColour(colour::content.withAlpha(0.8f));
    g.fillRect(axis_.x(model_.toView(now), width) - 2, 0.0f, 5.0f, height);
    g.setColour(colour::content); // el tirador se va con el raton
    g.fillRect(barHandle(barDrag_).expanded(3.0f, 2.0f).withTop(0.0f));
    g.setColour(colour::accentLine.withAlpha(0.14f));
    g.fillRect(axis_.x(model_.toView(before), width), static_cast<float>(kRuler),
               axis_.x(model_.toView(after), width) - axis_.x(model_.toView(before), width), height - kRuler);
    const float dashes[] = {4.0f, 4.0f};
    g.setColour(colour::ink.withAlpha(0.55f));
    for (const auto& [from, until] : {std::pair{before, to}, std::pair{to, after}})
        for (int k = 1; k < size && until > from; ++k) {
            const float bx = axis_.x(model_.toView(from + (until - from) * k / size), width);
            g.drawDashedLine({bx, static_cast<float>(kRuler), bx, height}, dashes, 2, 1.0f);
        }
    if (strongHits) { // donde se puede pegar
        const double reach = juce::jmax(0.6, 40 * axis_.length / juce::jmax(1, width));
        for (double hit : strongHits(to - reach, to + reach)) {
            const float hx = axis_.x(model_.toView(hit), width);
            const bool on = std::abs(hit - to) < 1e-4;
            g.setColour(colour::accentLine.withAlpha(on ? 1.0f : 0.6f));
            juce::Path mark;
            mark.addTriangle(hx - 5, height - 3, hx + 5, height - 3, hx, height - (on ? 16.0f : 12.0f));
            g.fillPath(mark);
            g.fillRect(hx - 0.5f, height - 34, 1.0f, 20.0f);
        }
    }
    g.setColour(colour::accentLine);
    g.fillRect(x - 1.5f, static_cast<float>(kRuler) - 6, 3.0f, height - kRuler + 6);
    drawHandle(g, x, lineNumber(barDrag_), true, false);
    const juce::String text = juce::String::formatted("%+.2f s", to - now) + tx("  ·  Alt: sin imán");
    const float boxWidth = juce::GlyphArrangement::getStringWidth(uiFont(12.0f), text) + 16;
    const juce::Rectangle<float> box(juce::jlimit(2.0f, juce::jmax(2.0f, width - boxWidth - 2), x + 10), kTop + 4.0f, boxWidth, 20.0f);
    g.setColour(colour::panel);
    g.fillPath(squircle(box, 6));
    g.setColour(colour::text);
    g.setFont(uiFont(12.0f));
    g.drawText(text, box, juce::Justification::centred, false);
}

void WaveformView::selectBar(int line) {
    selectedBar_ = model_.data.barLines.empty() ? -1 : juce::jlimit(-1, static_cast<int>(model_.data.barLines.size()) - 1, line);
    overlay_.repaint();
}

void WaveformView::setShowBeats(bool show) {
    showBeats_ = show;
    if (!show) selectedTime_ = -1;
    content_.repaint();
    changedSelection();
}

void WaveformView::setGain(float gain) {
    gain_ = juce::jlimit(1.0f, 8.0f, gain);
    content_.repaint();
}

void WaveformView::setHighlight(double fromView, double toView) {
    highlightFrom_ = fromView;
    highlightTo_ = toView;
    overlay_.repaint();
}

void WaveformView::setProposal(std::vector<double> sourceTimes) {
    proposal_ = std::move(sourceTimes);
    overlay_.repaint();
}

juce::String WaveformView::getTooltip() {
    if (barDrag_ >= 0 || !model_.hasGrid()) return {};
    const auto p = getMouseXYRelative().toFloat();
    if (const int i = barHandleAt(p); i >= 0) {
        const auto name = tx("Compás ") + juce::String(lineNumber(i)) + ". ";
        return name + tx(model_.result ? "Clic para elegirlo; arrastra para elegir varios." : "Arrastra para mover su 1. Clic para elegirlo.");
    }
    return {};
}

void WaveformView::mouseExit(const juce::MouseEvent&) {
    hoverZone_ = Zone::none;
    hoverHit_.reset();
    overlay_.repaint();
    if (hoverBar_ >= 0) {
        hoverBar_ = -1;
        overlay_.repaint();
    }
}

// Una franja fina arriba con un icono: avisa sin tapar la onda.
void WaveformView::paintDoubts(juce::Graphics& g) {
    const int width = getWidth();
    for (const auto& d : visibleDoubts(model_.data)) {
        const float x0 = axis_.x(model_.toView(d.from), width);
        const float x1 = juce::jmax(x0 + 3, axis_.x(model_.toView(d.to), width));
        if (x1 < 0 || x0 > static_cast<float>(width)) continue;
        g.setColour(colour::doubt);
        g.fillRect(x0, static_cast<float>(kTop) + 1, juce::jmin(x1 - x0, 18.0f), 3.0f); // solo la señal: sin rayas largas
        warningIcon(g, juce::jmax(x0, 0.0f) + 3, kTop + 5);
    }
}

// Que se hace (o se propone) en cada compas raro, y donde esta la cuenta de entrada.
void WaveformView::paintBarTags(juce::Graphics& g) {
    tags_.clear();
    const int width = getWidth();
    const auto y = static_cast<float>(getHeight()) - 38;
    const auto tag = [&](float x, const juce::String& text, bool applied, double id) {
        const float w = juce::GlyphArrangement::getStringWidth(uiFont(11.5f, true), text) + 12;
        const juce::Rectangle<float> box(x + 2, y, w, 17);
        g.setColour(colour::panel);
        g.fillRoundedRectangle(box, 5);
        g.setColour(applied ? colour::text : colour::doubt);
        g.drawRoundedRectangle(box, 5, applied ? 1.0f : 1.5f);
        g.fillRect(x - 0.5f, y - 8, 1.5f, 25.0f);
        g.setColour(colour::text);
        g.setFont(uiFont(11.5f, true));
        g.drawText(text, box, juce::Justification::centred, false);
        if (id >= 0 && !model_.result) tags_.push_back({box, id});
    };
    const int size = model_.beatsPerBar();
    for (const auto& e : model_.data.bars) {
        if (e.issue.kind == pipo::BarIssue::Kind::slip && e.action != 0) continue; // ya se ve en los pulsos
        if (!e.chosen && e.action == 0 && e.issue.confidence < pipo::kAutoBarConfidence) continue; // sin pruebas, no se senala
        const float x = axis_.x(model_.toView(e.issue.time), width);
        if (x < -80 || x > static_cast<float>(width)) continue;
        auto shown = e;
        shown.action = e.action != 0 ? e.action : e.recommended;
        shown.overlap = false;
        const int delta = barDelta(shown, size);
        juce::String text;
        if (e.issue.kind == pipo::BarIssue::Kind::unclear) text = tx("¿Compás?");
        else if (e.action != 0 && !e.overlap) text = (delta < 0 ? tx("Recortado −") : juce::String("Agrandado +")) + juce::String(std::abs(delta));
        else if (std::any_of(model_.data.sections.begin(), model_.data.sections.end(),
                             [&](const SectionEntry& m) { return m.metre && m.mode != 0 && std::abs(m.id - e.id) < 0.5; }))
            text = tx("Compás de ") + juce::String(e.issue.beats);
        else if (e.chosen) continue;
        else text = tx(delta < 0 ? (delta == -1 ? "¿Sobra " : "¿Sobran ") : (delta == 1 ? "¿Falta " : "¿Faltan ")) + juce::String(std::abs(delta)) + "?";
        tag(x, text, e.action != 0 && !e.overlap, e.issue.kind == pipo::BarIssue::Kind::slip ? -1.0 : e.id);
    }
    if (tagId_ >= 0 && tagBeat_ >= 0) { // a medio arrastrar
        const auto& times = model_.data.beats->analysis.map.beatTimes();
        const float x = axis_.x(times[static_cast<std::size_t>(tagBeat_)], width);
        g.setColour(colour::focus);
        g.fillRect(x - 1.0f, 0.0f, 2.0f, static_cast<float>(getHeight()));
        tag(x, tx("Aquí"), true, -1);
    }
    if (model_.result && model_.data.result && model_.data.result->countBeats > 0) {
        const float x = axis_.x(0, width);
        if (x > -80) tag(juce::jmax(0.0f, x), "Cuenta", true, -1);
    }
}

void WaveformView::paintWave(juce::Graphics& g) {
    const int width = getWidth();
    const bool result = model_.result && model_.data.result;
    const auto& audio = result ? *model_.data.result->audio : *model_.data.song->audio;
    const auto& low = result ? model_.data.result->low : model_.data.song->low;
    const auto& high = result ? model_.data.result->high : model_.data.song->high;
    const float top = kTop + 6.0f, bottom = static_cast<float>(getHeight()) - 4;
    const float middle = (top + bottom) / 2, half = (bottom - top) / 2 * 0.94f;
    const double perPixel = axis_.length / juce::jmax(1, width) * audio.sampleRate; // muestras
    const bool fine = perPixel < SongData::kPeakBlock * 1.5;
    const int channels = audio.numChannels();
    juce::RectangleList<float> columns;
    columns.ensureStorageAllocated(width);
    for (int x = 0; x < width; ++x) {
        const double s0 = axis_.time(static_cast<float>(x), width) * audio.sampleRate;
        if (s0 >= static_cast<double>(audio.frames())) break;
        float lo = 0, hi = 0;
        if (fine) {
            const auto from = static_cast<std::size_t>(juce::jmax(0.0, s0));
            const auto to = juce::jmin(audio.frames(), static_cast<std::size_t>(juce::jmax(0.0, s0 + perPixel)) + 1);
            for (auto i = from; i < to; ++i) {
                float v = audio.channels[0][i];
                if (channels > 1) v = 0.5f * (v + audio.channels[1][i]);
                lo = juce::jmin(lo, v);
                hi = juce::jmax(hi, v);
            }
        } else {
            const auto from = static_cast<std::size_t>(juce::jmax(0.0, s0 / SongData::kPeakBlock));
            const auto to = juce::jmax(from + 1, static_cast<std::size_t>((s0 + perPixel) / SongData::kPeakBlock));
            for (auto i = from; i < juce::jmin(to, low.size()); ++i) {
                lo = juce::jmin(lo, low[i]);
                hi = juce::jmax(hi, high[i]);
            }
        }
        const float y0 = middle - juce::jlimit(-1.0f, 1.0f, hi * gain_) * half, y1 = middle - juce::jlimit(-1.0f, 1.0f, lo * gain_) * half;
        columns.addWithoutMerging({static_cast<float>(x), y0, 1.0f, juce::jmax(1.0f, y1 - y0)});
    }
    g.setColour(colour::wave.withAlpha(0.92f));
    g.fillRectList(columns);
}

// Circulo: automatico. Rombo: fijado a mano. Oro con un 1: primer tiempo.
void WaveformView::drawMarker(juce::Graphics& g, float x, bool fixed, bool one, bool selected) const {
    const auto tint = one ? colour::accentLine : colour::marker;
    g.setColour(tint.withAlpha(fixed || one || selected ? 0.95f : 0.5f));
    g.fillRect(x - 0.5f, static_cast<float>(kHandleY), fixed || selected ? 2.0f : 1.0f, static_cast<float>(getHeight() - kHandleY - 2));
    const float r = one ? 7.0f : 5.0f;
    juce::Path shape;
    if (fixed) shape.addQuadrilateral(x, kHandleY - r - 1, x + r + 1, kHandleY, x, kHandleY + r + 1, x - r - 1, kHandleY);
    else shape.addEllipse(x - r, kHandleY - r, 2 * r, 2 * r);
    g.setColour(tint);
    g.fillPath(shape);
    if (one) {
        g.setColour(colour::onGold);
        g.setFont(uiFont(10.5f, true));
        g.drawText("1", juce::Rectangle<float>(x - 7, kHandleY - 7, 14, 14), juce::Justification::centred, false);
    }
    if (selected) {
        g.setColour(colour::accentLine);
        g.drawEllipse(x - 10, kHandleY - 10, 20, 20, 2.0f);
    }
}

void WaveformView::paintMarkers(juce::Graphics& g) {
    if (!markersVisible()) return;
    const auto& beats = *model_.data.beats;
    const auto& times = beats.analysis.map.beatTimes();
    const int selected = selectedMarker();
    for (std::size_t i = 0; i < times.size(); ++i) {
        if (times[i] < axis_.start - 0.5 || times[i] > axis_.start + axis_.length + 0.5 || times[i] < 0 ||
            times[i] > model_.duration())
            continue;
        drawMarker(g, axis_.x(times[i], getWidth()), beats.anchor[i] >= 0, model_.isDownbeat(static_cast<double>(i)),
                   static_cast<int>(i) == selected);
    }
}

void WaveformView::paintOverlay(juce::Graphics& g) {
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    if (model_.hasSong()) {
        if (highlightTo_ > highlightFrom_) { // el sitio que se escucha
            const float x0 = axis_.x(highlightFrom_, width), x1 = axis_.x(highlightTo_, width);
            g.setColour(colour::gold.withAlpha(colour::dark ? 0.16f : 0.2f));
            g.fillRect(x0, static_cast<float>(kRuler), x1 - x0, height - kRuler);
            g.setColour(colour::accentLine);
            g.drawRect(juce::Rectangle<float>(x0, static_cast<float>(kRuler), juce::jmax(2.0f, x1 - x0), height - kRuler - 1), 2.0f);
        }
        for (double t : proposal_) {
            const float x = axis_.x(model_.toView(t), width);
            const float dashes[] = {7.0f, 4.0f};
            g.setColour(colour::focus);
            g.drawDashedLine({x, static_cast<float>(kRuler), x, height}, dashes, 2, 2.0f);
            juce::Path tip;
            tip.addTriangle(x - 6, static_cast<float>(kRuler), x + 6, static_cast<float>(kRuler), x, kRuler + 9.0f);
            g.fillPath(tip);
        }
        paintArrangeOverlay(g);
        paintPull(g);
        if (model_.hasGrid()) {
            const int active = hoverBar_ >= 0 ? hoverBar_ : selectedBar_;
            if (barDrag_ < 0 && active >= 0)
                if (const auto box = barHandle(active); !box.isEmpty())
                    drawHandle(g, box.getCentreX(), lineNumber(active), true,
                               model_.data.barLines[static_cast<std::size_t>(active)].pinned);
            paintBarDrag(g);
        }
        if (model_.result && model_.hasGrid() && hasSelection()) {
            const float x0 = axis_.x(model_.timeAt(selectionFrom_), width), x1 = axis_.x(model_.timeAt(selectionTo_), width);
            g.setColour(colour::dark ? colour::ink.withAlpha(0.14f) : colour::gold.withAlpha(0.18f));
            g.fillRect(x0, 0.0f, x1 - x0, height);
            g.setColour(colour::accentLine);
            g.fillRect(x0 - 1, 0.0f, 2.0f, height);
            g.fillRect(x1 - 1, 0.0f, 2.0f, height);
            g.fillRect(x0, 0.0f, x1 - x0, 3.0f);
        }
        if (dragging_ && dragIndex_ >= 0 && model_.hasGrid()) {
            const double from = model_.data.beats->analysis.map.beatTimes()[static_cast<std::size_t>(dragIndex_)];
            const float x0 = axis_.x(from, width), x1 = axis_.x(dragTime_, width);
            g.setColour(colour::content.withAlpha(0.65f));
            g.fillRect(x0 - 2, static_cast<float>(kHandleY + 8), 4.0f, height - kHandleY - 8);
            drawMarker(g, x1, true, model_.isDownbeat(dragIndex_), true);
            const auto text = juce::String::formatted("%+.0f ms", (dragTime_ - from) * 1000);
            g.setColour(colour::panel);
            g.fillPath(squircle({x1 + 14, kHandleY - 10.0f, 62, 20}, 6));
            g.setColour(colour::text);
            g.setFont(uiFont(12.0f));
            g.drawText(text, juce::Rectangle<float>(x1 + 14, kHandleY - 10.0f, 62, 20), juce::Justification::centred, false);
        }
        const float x = axis_.x(playhead_, width);
        g.setColour(colour::accentLine);
        g.fillRect(x - 1.0f, 0.0f, 2.0f, height);
        juce::Path head;
        head.addTriangle(x - 5, 0, x + 5, 0, x, 7);
        g.fillPath(head);
    }
    if (hasKeyboardFocus(false)) {
        g.setColour(colour::focus.withAlpha(0.8f));
        g.strokePath(squircle(getLocalBounds().toFloat().reduced(1), 10), juce::PathStrokeType(1.5f));
    }
}

// --- Raton y teclado ---

void WaveformView::mouseMove(const juce::MouseEvent& e) {
    const auto t = targetAt(e.position);
    const auto hit = t.zone == Zone::hit ? std::optional<double>(t.hit) : std::nullopt;
    if (t.zone != hoverZone_ || t.section != hoverSection_ || hit != hoverHit_) {
        hoverZone_ = t.zone;
        hoverSection_ = t.section;
        hoverHit_ = hit;
        overlay_.repaint();
    }
    const int handle = barHandleAt(e.position);
    if (handle != hoverBar_) {
        hoverBar_ = handle;
        overlay_.repaint();
    }
    if (t.zone == Zone::edgeStart || t.zone == Zone::edgeEnd) return setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    if (t.zone == Zone::hit || t.zone == Zone::block) return setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    setMouseCursor(handle >= 0 ? (model_.result ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::DraggingHandCursor)
                   : markerAt(e.position) >= 0 ? juce::MouseCursor::LeftRightResizeCursor
                   : model_.result ? juce::MouseCursor::IBeamCursor : juce::MouseCursor::NormalCursor);
}

void WaveformView::mouseDown(const juce::MouseEvent& e) {
    if (!model_.hasSong()) return;
    grabKeyboardFocus();
    dragging_ = false;
    selecting_ = false;
    dragIndex_ = markerAt(e.position);
    tagId_ = -1;
    tagBeat_ = -1;
    selectedBar_ = -1;
    barDrag_ = barClick_ = -1;
    barMoved_ = false;
    barSelecting_ = pulling_ = pullMoved_ = edgeMoved_ = false;
    edge_ = Zone::none;
    if (highlightTo_ > highlightFrom_) setHighlight(0, 0);
    const auto target = targetAt(e.position);
    if (e.mods.isPopupMenu()) { // boton derecho o Ctrl + clic
        dragIndex_ = -1;
        if (model_.hasGrid()) {
            if (const int marker = markerAt(e.position); marker >= 0) {
                selectMarker(marker);
                showMenu(target.time, marker);
            } else if (onContext) {
                onContext(e.position);
            }
        }
        return;
    }
    if (model_.hasGrid() && markerAt(e.position) < 0) {
        const bool shift = e.mods.isShiftDown() && target.zone != Zone::handle;
        if (shift || target.zone == Zone::ruler || target.zone == Zone::lane) {
            barAnchor_ = target.bar;
            barSelecting_ = true;
            selectBars(target.bar, target.bar);
            return;
        }
        if (target.zone == Zone::hit) {
            pulling_ = true;
            pullHit_ = target.hit;
            pullTo_ = model_.toView(target.hit);
            return;
        }
        if (target.zone == Zone::edgeStart || target.zone == Zone::edgeEnd || target.zone == Zone::block) {
            for (const auto& b : blocks())
                if (std::abs(b.id - target.section) < 1.0e-6) {
                    edge_ = target.zone;
                    edgeId_ = b.id;
                    edgeFrom_ = grabFrom_ = b.from;
                    edgeTo_ = grabTo_ = b.to;
                    grabBar_ = target.bar;
                    return;
                }
        }
        if (target.zone == Zone::handle) barAnchor_ = target.bar;
    }
    clearBars();
    if (!e.mods.isPopupMenu() && model_.hasGrid()) {
        if (const int i = barHandleAt(e.position); i >= 0) {
            barClick_ = i;
            dragIndex_ = -1;
            if (!model_.result) {
                barDrag_ = i;
                const double line = model_.data.barLines[static_cast<std::size_t>(i)].time;
                barRange_ = barLimits ? barLimits(line) : std::pair{line, line};
            }
            return;
        }
        if (const int i = barLineAt(e.position); i >= 0) {
            barClick_ = i;
            dragIndex_ = -1;
            return;
        }
    }
    if (!e.mods.isPopupMenu())
        for (const auto& [box, id] : tags_)
            if (box.expanded(2).contains(e.position)) {
                tagId_ = id;
                dragIndex_ = -1;
                return;
            }
    const double time = juce::jlimit(0.0, model_.duration(), axis_.time(e.position.x, getWidth()));
    if (e.position.y >= kTop && e.position.y < kTop + 18 && !e.mods.isPopupMenu()) { // la franja de avisos
        for (const auto& d : visibleDoubts(model_.data))
            if (time >= model_.toView(d.from) - 0.2 && time <= model_.toView(d.to) && onWarningClicked) onWarningClicked();
    }
    if (dragIndex_ >= 0) {
        selectMarker(dragIndex_);
        return;
    }
    if (model_.result && model_.hasGrid()) {
        const double beat = model_.snapBeat(model_.beatAt(time), grid_);
        if (e.mods.isShiftDown() && hasSelection()) {
            anchorBeat_ = beat < selectionFrom_ ? selectionTo_ : selectionFrom_;
            selecting_ = true;
            select(anchorBeat_, beat);
        } else {
            anchorBeat_ = beat;
        }
    } else {
        selectMarker(-1);
        if (onSeek) onSeek(time);
    }
}

void WaveformView::mouseDrag(const juce::MouseEvent& e) {
    if (!model_.hasSong() || e.mods.isPopupMenu()) return;
    const double time = juce::jlimit(0.0, model_.duration(), axis_.time(e.position.x, getWidth()));
    if (barSelecting_) {
        const long long bar = barAtView(time);
        selectBars(juce::jmin(barAnchor_, bar), juce::jmax(barAnchor_, bar));
        return;
    }
    if (pulling_) {
        if (pullMoved_ || e.getDistanceFromDragStart() > 3)
            previewPull(pullHit_, e.mods.isAltDown() ? time : nearestLine(time, pullUnit_));
        return;
    }
    if (edge_ != Zone::none) {
        if (edgeMoved_ || e.getDistanceFromDragStart() > 3) dragSection(e.position);
        return;
    }
    if (model_.result && barClick_ >= 0 && e.getDistanceFromDragStart() > 5) { // arrastrar por los numeros elige compases
        barSelecting_ = true;
        barClick_ = -1;
        return;
    }
    if (barClick_ >= 0) { // un tiron corto no es arrastrar: cuesta equivocarse
        if (barDrag_ >= 0 && (barMoved_ || e.getDistanceFromDragStart() > 5))
            previewBarDrag(barDrag_, barDragTime(e.position.x, e.mods.isAltDown()));
    } else if (tagId_ >= 0) {
        if (e.getDistanceFromDragStart() > 3) {
            tagBeat_ = model_.data.beats->indexNear(time);
            content_.repaint();
        }
    } else if (dragIndex_ >= 0) {
        if (dragging_ || e.getDistanceFromDragStart() > 3) {
            const auto& times = model_.data.beats->analysis.map.beatTimes();
            const auto i = static_cast<std::size_t>(dragIndex_);
            const double low = i > 0 ? times[i - 1] + 0.06 : 0.0;
            const double high = i + 1 < times.size() ? times[i + 1] - 0.06 : model_.duration();
            previewDrag(dragIndex_, juce::jlimit(low, juce::jmax(low, high), dragTimeAt(e.position.x)));
        }
    } else if (model_.result && model_.hasGrid()) {
        if (selecting_ || e.getDistanceFromDragStart() > 3) {
            selecting_ = true;
            const double end = model_.floorBeat(model_.beatAt(model_.duration()), grid_);
            select(juce::jmin(anchorBeat_, end), juce::jlimit(0.0, end, model_.snapBeat(model_.beatAt(time), grid_)));
        }
    } else if (onSeek) {
        onSeek(time);
    }
}

void WaveformView::mouseUp(const juce::MouseEvent& e) {
    if (!model_.hasSong() || e.mods.isPopupMenu()) return;
    const double time = juce::jlimit(0.0, model_.duration(), axis_.time(e.position.x, getWidth()));
    if (barSelecting_) {
        barSelecting_ = false;
        return;
    }
    if (pulling_) {
        const bool moved = pullMoved_;
        const double to = pullTo_;
        pulling_ = pullMoved_ = false;
        hoverHit_.reset();
        overlay_.repaint();
        if (moved && onPull) onPull(pullHit_, to, !e.mods.isAltDown());
        else if (onSeek) onSeek(model_.toView(pullHit_));
        return;
    }
    if (edge_ != Zone::none) {
        const bool moved = edgeMoved_ && (edgeFrom_ != grabFrom_ || edgeTo_ != grabTo_);
        const bool block = edge_ == Zone::block;
        edge_ = Zone::none;
        edgeMoved_ = false;
        overlay_.repaint();
        if (moved && onSectionRange) onSectionRange(edgeId_, edgeFrom_, edgeTo_);
        else if (!moved && block) selectBars(grabFrom_, grabTo_ - 1);
        return;
    }
    if (barClick_ >= 0) {
        const int line = barClick_;
        const bool moved = barMoved_;
        const double to = barDragTo_;
        barClick_ = barDrag_ = -1;
        barMoved_ = false;
        overlay_.repaint();
        if (line >= static_cast<int>(model_.data.barLines.size())) return;
        if (moved) {
            if (onMoveBar) onMoveBar(model_.data.barLines[static_cast<std::size_t>(line)].time, to);
        } else {
            selectBars(barAnchor_, barAnchor_);
        }
    } else if (tagId_ >= 0) {
        const double id = tagId_;
        const int beat = tagBeat_;
        tagId_ = -1;
        tagBeat_ = -1;
        content_.repaint();
        if (beat >= 0 && onMoveBarFix) onMoveBarFix(id, beat);
    } else if (dragIndex_ >= 0) {
        const int index = dragIndex_;
        const bool moved = dragging_;
        const double to = dragTime_;
        dragIndex_ = -1;
        dragging_ = false;
        overlay_.repaint();
        if (moved && onMoveMarker) {
            selectedTime_ = to;
            onMoveMarker(index, to);
        } else if (onSeek) {
            onSeek(juce::jmax(0.0, model_.data.beats->analysis.map.beatTimes()[static_cast<std::size_t>(index)]));
        }
    } else if (model_.result && !selecting_) {
        select(0, 0);
        if (onSeek) onSeek(time);
    }
}

void WaveformView::mouseDoubleClick(const juce::MouseEvent& e) {
    if (model_.hasGrid() && e.position.y >= kRuler && e.position.y < kTop) {
        if (onLaneDouble) onLaneDouble(barAtView(axis_.time(e.position.x, getWidth())));
        return;
    }
    if (!model_.hasGrid() || markerAt(e.position) >= 0 || barHandleAt(e.position) >= 0) return;
    const double time = juce::jlimit(0.0, model_.duration(), axis_.time(e.position.x, getWidth()));
    if (model_.result) {
        const auto bar = model_.grid().barAt(model_.beatAt(time));
        select(bar.start, juce::jmin(bar.start + bar.beats, model_.beatAt(model_.duration())));
    } else if (markersVisible() && onAddMarker) {
        onAddMarker(dragTimeAt(e.position.x));
    } else {
        selectBars(barAtView(time), barAtView(time));
    }
}

juce::PopupMenu WaveformView::barFixMenu(int beat, int action) {
    juce::PopupMenu menu;
    const juce::Component::SafePointer<WaveformView> safe(this);
    for (int n = 1; n <= model_.data.grid.beatsPerBar; ++n)
        menu.addItem(juce::String(n) + (n == 1 ? " tiempo" : " tiempos"), [safe, beat, action, n] {
            if (safe != nullptr && safe->onAddBarFix) safe->onAddBarFix(beat, action, n);
        });
    return menu;
}

void WaveformView::showMenu(double time, int marker) {
    if (!model_.hasGrid()) return;
    juce::PopupMenu menu;
    const juce::Component::SafePointer<WaveformView> safe(this);
    const auto item = [&](const char* text, bool enabled, std::function<void()> action) {
        menu.addItem(tx(text), enabled, false, [safe, action] {
            if (safe != nullptr) action();
        });
    };
    if (model_.result) {
        item("Borrar la selección", hasSelection(), [this] { if (onDeleteSelection) onDeleteSelection(); });
    } else {
        item("Este es el 1", marker >= 0, [this, marker] { if (onSetOne) onSetOne(marker); });
        item("Borrar marcador", marker >= 0, [this, marker] { if (onDeleteMarker) onDeleteMarker(marker); });
        item("Restablecer marcador", marker >= 0 && model_.data.beats->anchor[static_cast<std::size_t>(juce::jmax(0, marker))] >= 0,
             [this, marker] { if (onResetMarker) onResetMarker(marker); });
        item("Añadir marcador aquí", marker < 0, [this, time] { if (onAddMarker) onAddMarker(time); });
        if (marker >= 0) {
            menu.addSeparator();
            menu.addSubMenu("Agrandar el compás desde este pulso", barFixMenu(marker, 2));
            menu.addSubMenu(tx("Recortar desde este pulso"), barFixMenu(marker, 1));
        }
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition().withParentComponent(getTopLevelComponent()));
}

void WaveformView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (e.mods.isAltDown()) { // alto de la onda, solo el dibujo
        setGain(gain_ * std::pow(1.6f, wheel.deltaY + wheel.deltaX));
        return;
    }
    if (!model_.hasSong()) return;
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        axis_.zoom(std::pow(2.0, -(wheel.deltaY + wheel.deltaX) * 1.6), axis_.time(e.position.x, getWidth()));
    else
        axis_.set(axis_.start - (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY) * axis_.length * 0.5,
                  axis_.length);
    if (onAxisChanged) onAxisChanged();
}

void WaveformView::mouseMagnify(const juce::MouseEvent& e, float scale) {
    if (!model_.hasSong() || scale <= 0) return;
    axis_.zoom(1.0 / scale, axis_.time(e.position.x, getWidth()));
    if (onAxisChanged) onAxisChanged();
}

bool WaveformView::keyPressed(const juce::KeyPress& key) {
    if (!model_.hasSong() || key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown()) return false;
    const int marker = selectedMarker();
    const bool left = key.isKeyCode(juce::KeyPress::leftKey), right = key.isKeyCode(juce::KeyPress::rightKey);
    const auto c = key.getTextCharacter();
    const auto mods = key.getModifiers();
    if (marker < 0 && model_.hasGrid() && mods.isAltDown() && (left || right) && barsFrom_ > 0 && onSectionRange) {
        // Alt + flechas: mueve el final de la seccion elegida (con Mayus, el principio).
        for (const auto& block : blocks())
            if (block.from <= barsFrom_ && block.to > barsFrom_) {
                const long long step = left ? -1 : 1;
                const long long from = mods.isShiftDown() ? juce::jlimit<long long>(1, block.to - 1, block.from + step) : block.from;
                const long long to =
                    mods.isShiftDown() ? block.to : juce::jlimit<long long>(from + 1, lastBar() + 1, block.to + step);
                onSectionRange(block.id, from, to);
                selectBars(from, to - 1);
                break;
            }
        return true;
    }
    if (marker < 0 && !showBeats_ && model_.hasGrid()) { // por compases
        if (c == ',' || c == '.' || c == ';' || c == ':') { // con Mayus, amplia lo elegido
            const bool extend = c == ';' || c == ':';
            const long long step = c == ',' || c == ';' ? -1 : 1;
            long long from = barsFrom_, to = barsTo_;
            if (from <= 0) from = to = barAtView(playhead_);
            else if (extend && step > 0) ++to;
            else if (extend) --from;
            else from = to = from + step;
            selectBars(from, to);
            if (const double at = barView(barsFrom_); at < axis_.start || at > axis_.start + axis_.length) {
                axis_.set(at - 6, 12);
                if (onAxisChanged) onAxisChanged();
            }
            return true;
        }
        if (barsFrom_ > 0 && (left || right) && !model_.result && onMoveBar) { // afinar el "1" elegido
            const double step = (mods.isShiftDown() ? 0.01 : 0.001) * (left ? -1 : 1);
            const long long bar = barsFrom_;
            const auto at = barSourceTime(model_.data, bar);
            for (const auto& line : model_.data.barLines)
                if (at && std::abs(line.time - *at) < 0.05) {
                    onMoveBar(line.time, line.time + step);
                    selectBars(bar, bar);
                    return true;
                }
        }
    }
    if (juce::CharacterFunctions::toLowerCase(c) == 'q' && model_.result && onArrangeKey) {
        onArrangeKey();
        return true;
    }
    if (key == juce::KeyPress(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier, 0) && onContext) {
        const float x = barsFrom_ > 0 ? barSelectionBox().getCentreX() : axis_.x(playhead_, getWidth());
        onContext({x, barsFrom_ > 0 ? kRuler + 4.0f : getHeight() * 0.6f});
        return true;
    }
    if (left || right) {
        if (marker >= 0 && onMoveMarker) {
            const double step = (key.getModifiers().isShiftDown() ? 0.01 : 0.001) * (left ? -1 : 1);
            const double to = selectedTime_ + step;
            selectedTime_ = to;
            onMoveMarker(marker, to);
        } else if (onSeek) {
            const double step = (key.getModifiers().isShiftDown() ? 10.0 : 2.0) * (left ? -1 : 1);
            onSeek(juce::jlimit(0.0, model_.duration(), playhead_ + step));
        }
        return true;
    }
    if (c == ',' || c == '.') {
        if (model_.result || !model_.hasGrid()) return true;
        const int from = marker >= 0 ? marker : model_.data.beats->indexNear(playhead_);
        selectMarker(juce::jlimit(0, static_cast<int>(model_.data.beats->key.size()) - 1, from + (marker >= 0 ? (c == ',' ? -1 : 1) : 0)));
        if (selectedTime_ >= 0 && (selectedTime_ < axis_.start || selectedTime_ > axis_.start + axis_.length || !markersVisible())) {
            axis_.set(selectedTime_ - 4, 8);
            if (onAxisChanged) onAxisChanged();
        }
        return true;
    }
    if (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey)) {
        if (model_.result && hasSelection() && onDeleteSelection) onDeleteSelection();
        else if (marker >= 0 && onDeleteMarker) onDeleteMarker(marker);
        return true;
    }
    if (c == '1' && marker >= 0 && onSetOne) {
        onSetOne(marker);
        return true;
    }
    if (key.isKeyCode(juce::KeyPress::escapeKey)) {
        clearBars();
        selectBar(-1);
        setHighlight(0, 0);
        selectMarker(-1);
        select(0, 0);
        return true;
    }
    if (c == '+' || c == '-') {
        axis_.zoom(c == '+' ? 0.5 : 2.0, juce::jlimit(axis_.start, axis_.start + axis_.length, playhead_));
        if (onAxisChanged) onAxisChanged();
        return true;
    }
    return false;
}

void TempoView::paint(juce::Graphics& g) {
    g.setColour(colour::content);
    g.fillPath(squircle(getLocalBounds().toFloat(), 8.0f));
    if (!model_.hasGrid()) return;
    const int width = getWidth(), height = getHeight();
    const auto& data = model_.data;
    const double target = data.settings.targetBpm;
    g.setFont(uiFont(11.5f));
    if (model_.result && !data.result->grid.singleTempo()) { // escalones
        const auto& grid = data.result->grid;
        const auto segments = grid.segments();
        double low = 1e9, high = 0, beat = 0;
        for (const auto& s : segments) low = juce::jmin(low, s.bpm), high = juce::jmax(high, s.bpm);
        const auto y = [&](double bpm) { return static_cast<float>(height - 8 - (bpm - low) / juce::jmax(1.0, high - low) * (height - 30)); };
        g.setColour(colour::marker);
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const double from = grid.seconds(beat);
            beat += segments[i].beats;
            const double to = i + 1 < segments.size() ? grid.seconds(beat) : data.result->audio->duration();
            const float x0 = axis_.x(from, width), x1 = axis_.x(to, width);
            g.fillRect(x0, y(segments[i].bpm), juce::jmax(1.0f, x1 - x0), 2.0f);
        }
        g.setColour(colour::text);
        g.drawText(tx("Tempo del resultado: ") + bpmText(low) + tx(" – ") + bpmText(high) + " BPM, con cambios", 8, 3, 360, 15,
                   juce::Justification::centredLeft);
        return;
    }
    if (model_.result) {
        g.setColour(colour::marker);
        g.fillRect(0.0f, height / 2.0f, static_cast<float>(width), 2.0f);
        g.setColour(colour::text);
        g.drawText(tx("Tempo del resultado: ") + bpmText(data.result->plan.targetBpm) + " BPM, fijo", 8, 3, 300, 15,
                   juce::Justification::centredLeft);
        return;
    }
    const auto& a = data.beats->analysis;
    const auto& times = a.map.beatTimes();
    double low = a.minBpm, high = a.maxBpm;
    if (target > 0 && std::abs(target / a.medianBpm - 1) < 0.15) {
        low = juce::jmin(low, target);
        high = juce::jmax(high, target);
    }
    const double margin = juce::jmax(0.8, (high - low) * 0.15);
    low -= margin;
    high += margin;
    const auto y = [&](double bpm) { return static_cast<float>(height - 4 - (bpm - low) / (high - low) * (height - 8)); };
    if (target > 0 && target >= low && target <= high) {
        const float dashes[] = {6.0f, 4.0f};
        g.setColour(colour::dim);
        g.drawDashedLine({0.0f, y(target), static_cast<float>(width), y(target)}, dashes, 2, 1.0f);
    }
    juce::Path path;
    bool started = false;
    const auto first = static_cast<std::size_t>(juce::jmax(0.0, a.firstBeat));
    const auto last = juce::jmin(times.size() - 1, static_cast<std::size_t>(juce::jmax(0.0, a.lastBeat)));
    for (std::size_t i = first; i + 4 <= last; ++i) {
        const float px = axis_.x(0.5 * (times[i] + times[i + 4]), width), py = y(240.0 / (times[i + 4] - times[i]));
        if (!started) path.startNewSubPath(px, py);
        else path.lineTo(px, py);
        started = true;
    }
    g.setColour(colour::marker);
    g.strokePath(path, juce::PathStrokeType(1.8f));
    const auto label = [&](const juce::String& text, int left, int top, int w) {
        g.setColour(colour::content.withAlpha(0.85f));
        g.fillRect(left, top, w, 14);
        g.setColour(colour::dim);
        g.drawText(text, left + 3, top, w - 3, 14, juce::Justification::centredLeft, false);
    };
    label(juce::String(high, 1), 4, 2, 40);
    label(juce::String(low, 1), 4, height - 16, 40);
    label(target > 0 ? "Tempo original (discontinua: " + bpmText(target) + ")" : juce::String("Tempo original"), width - 210, 2, 204);
}

} // namespace pipoapp
