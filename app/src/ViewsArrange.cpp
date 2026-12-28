// Parte de WaveformView: la linea de tempo y compas (marcadores y secciones), la seleccion de compases,
// jalar golpes a la rejilla y los menus contextuales.
#include <algorithm>
#include <cmath>

#include "Export.h"
#include "Text.h"
#include "Theme.h"
#include "Views.h"

namespace pipoapp {

namespace {
constexpr float kEdge = 6.0f; // a cada lado del borde: 12 px de agarre
constexpr float kHitReach = 7.0f;
} // namespace

// --- Compases (sin contar la entrada, que no tiene musica) ---

double WaveformView::barView(long long plain) const {
    const auto source = barSourceTime(model_.data, plain);
    return source ? model_.toView(*source) : 0.0;
}

long long WaveformView::lastBar() const {
    if (!model_.hasGrid() || model_.data.grid.time.empty() || !model_.data.beats) return 1;
    const auto& d = model_.data;
    const double beat = d.beats->analysis.map.beatAt(d.song->audio->duration()) - d.grid.firstBeat + d.grid.leadBeats;
    return std::max<long long>(1, d.grid.time.barAt(beat - 0.5).number);
}

long long WaveformView::barAtView(double time) const {
    if (!model_.hasGrid() || model_.data.grid.time.empty() || !model_.data.beats) return 1;
    const auto& d = model_.data;
    const double beat = d.beats->analysis.map.beatAt(model_.toSource(time)) - d.grid.firstBeat + d.grid.leadBeats;
    return juce::jlimit<long long>(1, lastBar(), d.grid.time.barAt(beat + 0.02).number);
}

// Linea de compas mas cercana (para soltar un borde).
long long WaveformView::barLineNear(double time) const {
    const long long bar = barAtView(time);
    return time - barView(bar) > barView(bar + 1) - time ? bar + 1 : bar;
}

// --- Secciones ---

std::vector<WaveformView::Block> WaveformView::blocks() const {
    std::vector<Block> out;
    if (!model_.hasGrid() || !model_.data.beats || model_.data.grid.time.empty()) return out;
    const int width = getWidth();
    for (const auto& s : model_.data.sections) {
        if (s.metre) continue;
        Block b;
        b.id = s.id;
        b.from = s.fromBar;
        b.to = s.toBar;
        b.added = s.added;
        b.dim = s.mode == 0;
        const bool slower = s.natural < s.base * 0.995, faster = s.natural > s.base * 1.005;
        const int bpm = s.mode == 2 && !s.steps.empty() ? s.steps.front() : s.bpm;
        b.text = juce::String(bpm) + (slower ? tx(" · más lento") : faster ? tx(" · más rápido") : juce::String());
        b.left = axis_.x(barView(s.fromBar), width);
        b.right = axis_.x(s.toEnd ? model_.duration() : barView(s.toBar), width);
        out.push_back(b);
    }
    return out;
}

juce::Rectangle<float> WaveformView::sectionBox(double id) const {
    for (const auto& b : blocks())
        if (std::abs(b.id - id) < 1.0e-6)
            return {b.left, static_cast<float>(kRuler), juce::jmax(2.0f, b.right - b.left), static_cast<float>(kLaneH)};
    return {};
}

// Los golpes fuertes que se pueden jalar: solo en el resultado y con sitio para apuntar.
std::vector<double> WaveformView::pullableHits() const {
    if (!model_.result || !model_.hasGrid() || !strongHits) return {};
    const double beats = model_.beatAt(axis_.start + axis_.length) - model_.beatAt(axis_.start);
    if (!(beats > 0) || getWidth() / beats < 20.0) return {};
    return strongHits(model_.toSource(axis_.start), model_.toSource(axis_.start + axis_.length));
}

std::optional<double> WaveformView::hitAt(juce::Point<float> p) const {
    if (p.y < kTop + 4) return {};
    std::optional<double> best;
    float distance = kHitReach;
    for (double hit : pullableHits())
        if (const float d = std::abs(axis_.x(model_.toView(hit), getWidth()) - p.x); d <= distance) distance = d, best = hit;
    return best;
}

// Prioridad: tirador de compas, golpe, borde de seccion, y lo demas (seleccionar o mover el cursor).
WaveformView::Target WaveformView::targetAt(juce::Point<float> p) const {
    Target t;
    if (!model_.hasGrid()) return t;
    t.time = juce::jlimit(0.0, model_.duration(), axis_.time(p.x, getWidth()));
    t.bar = barAtView(t.time);
    if (const int i = barHandleAt(p); i >= 0) {
        t.zone = Zone::handle;
        t.line = i;
        t.bar = barAtView(lineView(i) + 0.01);
        return t;
    }
    const bool inLane = p.y >= kRuler && p.y < kTop;
    if (p.y < kRuler) {
        t.zone = Zone::ruler;
        return t;
    }
    if (!inLane) {
        if (const auto hit = hitAt(p)) {
            t.zone = Zone::hit;
            t.hit = *hit;
            return t;
        }
    }
    const auto all = blocks();
    float nearest = kEdge + 0.01f;
    for (const auto& b : all) {
        if (const float d = std::abs(p.x - b.left); d < nearest) nearest = d, t.zone = Zone::edgeStart, t.section = b.id;
        if (const float d = std::abs(p.x - b.right); d < nearest) nearest = d, t.zone = Zone::edgeEnd, t.section = b.id;
    }
    if (t.zone != Zone::none) return t;
    for (const auto& b : all)
        if (p.x >= b.left && p.x < b.right) {
            t.section = b.id;
            if (inLane) {
                t.zone = Zone::block;
                return t;
            }
        }
    t.zone = inLane ? Zone::lane : Zone::body;
    return t;
}

void WaveformView::selectBars(long long from, long long to) {
    if (to < from) std::swap(from, to);
    barsFrom_ = juce::jlimit<long long>(1, lastBar(), from);
    barsTo_ = juce::jlimit<long long>(barsFrom_, lastBar(), to);
    overlay_.repaint();
    if (onBarSelection) onBarSelection();
}

void WaveformView::clearBars() {
    if (barsFrom_ == 0) return;
    barsFrom_ = barsTo_ = 0;
    overlay_.repaint();
    if (onBarSelection) onBarSelection();
}

std::optional<std::pair<long long, long long>> WaveformView::barSelection() const {
    if (barsFrom_ <= 0) return {};
    return std::pair{barsFrom_, barsTo_ + 1};
}

juce::Rectangle<float> WaveformView::barSelectionBox() const {
    if (barsFrom_ <= 0) return {};
    const float a = axis_.x(barView(barsFrom_), getWidth()), b = axis_.x(barView(barsTo_ + 1), getWidth());
    return {a, 0.0f, juce::jmax(2.0f, b - a), static_cast<float>(getHeight())};
}

// --- Arrastrar un borde o una seccion entera ---

void WaveformView::previewSection(double id, long long from, long long to) {
    edgeId_ = id;
    edgeFrom_ = from;
    edgeTo_ = to;
    edgeMoved_ = true;
    overlay_.repaint();
}

juce::String WaveformView::sectionDragText() const {
    if (!edgeMoved_) return {};
    const long long first = shownBar(model_.data, edgeFrom_), last = shownBar(model_.data, edgeTo_ - 1);
    auto text = tx("Compás ") + juce::String(first);
    if (last > first) text << " a " << last;
    if (const int bpm = tempoOfBars(model_.data, edgeFrom_, edgeTo_); bpm > 0) text << tx(" · va a ") << bpm << " BPM";
    return text;
}

void WaveformView::dragSection(juce::Point<float> p) {
    const double time = juce::jlimit(0.0, model_.duration(), axis_.time(p.x, getWidth()));
    const long long end = lastBar() + 1;
    long long from = grabFrom_, to = grabTo_;
    if (edge_ == Zone::edgeStart) from = juce::jlimit<long long>(1, to - 1, barLineNear(time));
    else if (edge_ == Zone::edgeEnd) to = juce::jlimit<long long>(from + 1, end, barLineNear(time));
    else {
        const long long shift = juce::jlimit<long long>(1 - grabFrom_, end - grabTo_, barAtView(time) - grabBar_);
        from += shift;
        to += shift;
    }
    previewSection(edgeId_, from, to);
}

// --- Jalar un golpe ---

double WaveformView::nearestLine(double view, double unit) const {
    const auto grid = model_.grid();
    const double beat = model_.beatAt(view);
    const auto bar = grid.barAt(beat + 0.001);
    const double step = std::min<double>(unit, bar.beats);
    return model_.timeAt(bar.start + std::round((beat - bar.start) / step) * step);
}

void WaveformView::previewPull(double hitSource, double targetView) {
    pullHit_ = hitSource;
    pullTo_ = targetView;
    pullMoved_ = true;
    overlay_.repaint();
}

juce::String WaveformView::offsetText(double hitSource) const {
    const double at = model_.toView(hitSource), off = 1000 * (at - nearestLine(at, pullUnit_));
    if (std::abs(off) < 3) return tx("en la rejilla");
    return tx("está ") + juce::String(juce::roundToInt(std::abs(off))) + tx(off > 0 ? " ms tarde" : " ms antes");
}

// Como quedaria la onda: solo cambia entre las dos lineas vecinas de la unidad elegida.
void WaveformView::paintPull(juce::Graphics& g) {
    const bool dragging = pullMoved_;
    if (!model_.result || !model_.data.result || (!dragging && !hoverHit_)) return;
    const double hit = dragging ? pullHit_ : *hoverHit_;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    const double at = model_.toView(hit);
    const float x = axis_.x(at, width);
    const auto label = [&](float left, const juce::String& text) {
        const float w = juce::GlyphArrangement::getStringWidth(uiFont(12.0f, true), text) + 16;
        const juce::Rectangle<float> box(juce::jlimit(2.0f, juce::jmax(2.0f, width - w - 2), left), kTop + 4.0f, w, 20.0f);
        g.setColour(colour::panel);
        g.fillPath(squircle(box, 6));
        g.setColour(colour::text);
        g.setFont(uiFont(12.0f, true));
        g.drawText(text, box, juce::Justification::centred, false);
    };
    const auto grip = [&](float at_) {
        g.setColour(colour::accentLine);
        g.fillRect(at_ - 1.5f, static_cast<float>(kTop), 3.0f, height - kTop);
        g.setColour(colour::gold);
        g.fillEllipse(at_ - 8, height - 30, 16, 16);
        g.setColour(colour::accentLine);
        g.drawEllipse(at_ - 8, height - 30, 16, 16, 1.5f);
    };
    if (!dragging) {
        grip(x);
        label(x + 10, offsetText(hit));
        return;
    }
    const double line = nearestLine(pullTo_, pullUnit_);
    const double beat = model_.beatAt(line);
    const double step = std::min<double>(pullUnit_, model_.grid().barAt(beat + 0.001).beats);
    const double a = model_.timeAt(beat - step), c = model_.timeAt(beat + step);
    const double to = juce::jlimit(a + 0.02, c - 0.02, pullTo_);
    const float xa = axis_.x(a, width), xc = axis_.x(c, width), xto = axis_.x(to, width);
    g.setColour(colour::content);
    g.fillRect(xa, static_cast<float>(kTop), xc - xa, height - kTop);
    g.setColour(colour::accentLine.withAlpha(0.14f));
    g.fillRect(xa, static_cast<float>(kTop), xc - xa, height - kTop);
    const auto& result = *model_.data.result;
    const double rate = result.audio->sampleRate;
    const float top = kTop + 6.0f, bottom = height - 4, middle = (top + bottom) / 2, half = (bottom - top) / 2 * 0.94f;
    const auto warped = [&](double view) { // que instante de antes suena aqui
        return view < to ? a + (view - a) * (at - a) / (to - a) : at + (view - to) * (c - at) / (c - to);
    };
    g.setColour(colour::wave.withAlpha(0.92f));
    for (int px = juce::jmax(0, juce::roundToInt(xa)); px < juce::jmin(width, juce::roundToInt(xc)); ++px) {
        const auto s0 = static_cast<std::size_t>(juce::jmax(0.0, warped(axis_.time(static_cast<float>(px), width)) * rate / SongData::kPeakBlock));
        const auto s1 = juce::jmax(s0 + 1, static_cast<std::size_t>(juce::jmax(0.0, warped(axis_.time(static_cast<float>(px + 1), width)) * rate / SongData::kPeakBlock)));
        float lo = 0, hi = 0;
        for (auto i = s0; i < juce::jmin(s1, result.low.size()); ++i) lo = juce::jmin(lo, result.low[i]), hi = juce::jmax(hi, result.high[i]);
        const float y0 = middle - juce::jlimit(-1.0f, 1.0f, hi * gain_) * half, y1 = middle - juce::jlimit(-1.0f, 1.0f, lo * gain_) * half;
        g.fillRect(static_cast<float>(px), y0, 1.0f, juce::jmax(1.0f, y1 - y0));
    }
    g.setColour(colour::dim);
    g.fillRect(xa, static_cast<float>(kTop), 1.0f, height - kTop);
    g.fillRect(xc, static_cast<float>(kTop), 1.0f, height - kTop);
    grip(xto);
    const double off = 1000 * (to - line);
    label(xto + 10, std::abs(off) < 1 ? tx("en la rejilla  ·  Alt: libre")
                                      : juce::String(juce::roundToInt(std::abs(off))) + tx(off > 0 ? " ms tarde" : " ms antes"));
}

// --- Dibujo de la linea de tempo y compas ---

void WaveformView::paintLane(juce::Graphics& g) {
    if (!model_.hasGrid() || model_.data.grid.time.empty()) return;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    g.setColour(colour::ink.withAlpha(colour::dark ? 0.07f : 0.05f));
    g.fillRect(0.0f, static_cast<float>(kRuler), static_cast<float>(width), static_cast<float>(kLaneH));
    const auto all = blocks();
    for (const auto& b : all) {
        if (b.right < 0 || b.left > static_cast<float>(width)) continue;
        const juce::Rectangle<float> box(b.left, kRuler + 1.0f, juce::jmax(2.0f, b.right - b.left), kLaneH - 2.0f);
        g.setColour(colour::gold.withAlpha(b.dim ? 0.06f : 0.12f));
        g.fillRect(box.getX(), static_cast<float>(kTop), box.getWidth(), height - kTop); // tinte sobre la onda
        g.setColour(colour::accentLine.withAlpha(b.dim ? 0.3f : 0.8f));
        g.fillRect(box.getX(), static_cast<float>(kTop), 1.0f, height - kTop);
        g.fillRect(box.getRight() - 1, static_cast<float>(kTop), 1.0f, height - kTop);
        g.setColour(b.dim ? colour::panel : colour::gold);
        g.fillRoundedRectangle(box, 4.0f);
        g.setColour(colour::accentLine);
        g.drawRoundedRectangle(box.reduced(0.5f), 4.0f, 1.0f);
        g.setColour(b.dim ? colour::dim : colour::onGold);
        g.setFont(uiFont(11.5f, true));
        const float left = juce::jmax(box.getX(), 0.0f) + 6;
        // Entero; si no cabe, solo el numero; si tampoco, nada.
        const float room = box.getRight() - left - 4;
        const auto fits = [&](const juce::String& t) { return juce::GlyphArrangement::getStringWidth(uiFont(11.5f, true), t) <= room; };
        const auto number = b.text.upToFirstOccurrenceOf(" ", false, false);
        if (fits(b.text) || fits(number))
            g.drawText(fits(b.text) ? b.text : number, juce::Rectangle<float>(left, box.getY(), room + 2, box.getHeight()),
                       juce::Justification::centredLeft, false);
    }
    // Marcadores: el tempo y el compas en cada cambio del audio que se oye.
    const auto marks = tempoMarks(model_.data);
    float taken = -1;
    for (std::size_t i = 0; i < marks.size(); ++i) {
        const auto& m = marks[i];
        const auto source = positionTime(model_.data, juce::String(m.bar));
        const float x = i == 0 ? juce::jmax(0.0f, axis_.x(model_.result ? 0.0 : (source ? *source : 0.0), width))
                               : axis_.x(source ? model_.toView(*source) : 0.0, width);
        const bool covered = std::any_of(all.begin(), all.end(), [x](const Block& b) { return !b.dim && x > b.left - 2 && x < b.right - 2; });
        juce::String text = bpmText(m.bpm);
        if (i == 0 || m.numerator != marks[i - 1].numerator || m.denominator != marks[i - 1].denominator)
            text << "  " << m.numerator << "/" << m.denominator;
        const float w = juce::GlyphArrangement::getStringWidth(uiFont(11.5f, true), text) + 10;
        if (covered || x > static_cast<float>(width) || x + w < 0 || x < taken) continue;
        const juce::Rectangle<float> box(x + 1, kRuler + 2.0f, w, kLaneH - 4.0f);
        g.setColour(colour::panel);
        g.fillRoundedRectangle(box, 4.0f);
        g.setColour(colour::dim);
        g.drawRoundedRectangle(box, 4.0f, 1.0f);
        g.setColour(colour::text);
        g.setFont(uiFont(11.5f, true));
        g.drawText(text, box, juce::Justification::centred, false);
        taken = box.getRight() + 2;
    }
}

// Bordes que se pueden agarrar, el arrastre en curso y los compases elegidos.
void WaveformView::paintArrangeOverlay(juce::Graphics& g) {
    if (!model_.hasGrid()) return;
    const int width = getWidth();
    const auto height = static_cast<float>(getHeight());
    if (barsFrom_ > 0) {
        const auto box = barSelectionBox();
        g.setColour(colour::dark ? colour::ink.withAlpha(0.13f) : colour::gold.withAlpha(0.2f));
        g.fillRect(box.withTop(static_cast<float>(kRuler)));
        g.setColour(colour::accentLine);
        g.fillRect(box.getX(), static_cast<float>(kRuler), 2.0f, height - kRuler);
        g.fillRect(box.getRight() - 2, static_cast<float>(kRuler), 2.0f, height - kRuler);
        g.fillRect(box.getX(), static_cast<float>(kRuler), box.getWidth(), 3.0f);
    }
    const auto grip = [&](float x) {
        g.setColour(colour::accentLine);
        g.fillRect(x - 2, static_cast<float>(kRuler), 4.0f, height - kRuler);
        const juce::Rectangle<float> knob(x - 7, kRuler + 1.0f, 14, kLaneH - 2.0f);
        g.fillRoundedRectangle(knob, 4);
        g.setColour(colour::content);
        juce::Path arrows;
        arrows.addTriangle(x - 5, knob.getCentreY(), x - 1.5f, knob.getCentreY() - 4, x - 1.5f, knob.getCentreY() + 4);
        arrows.addTriangle(x + 5, knob.getCentreY(), x + 1.5f, knob.getCentreY() - 4, x + 1.5f, knob.getCentreY() + 4);
        g.fillPath(arrows);
    };
    if (edgeMoved_) {
        const float a = axis_.x(barView(edgeFrom_), width), b = axis_.x(barView(edgeTo_), width);
        g.setColour(colour::gold.withAlpha(0.22f));
        g.fillRect(a, static_cast<float>(kRuler), b - a, height - kRuler);
        grip(a);
        grip(b);
        const auto text = sectionDragText();
        const float w = juce::GlyphArrangement::getStringWidth(uiFont(13.0f, true), text) + 18;
        const juce::Rectangle<float> box(juce::jlimit(2.0f, juce::jmax(2.0f, width - w - 2), (a + b - w) / 2), kTop + 6.0f, w, 24.0f);
        g.setColour(colour::panel);
        g.fillPath(squircle(box, 7));
        g.setColour(colour::accentLine);
        g.strokePath(squircle(box, 7), juce::PathStrokeType(1.0f));
        g.setColour(colour::text);
        g.setFont(uiFont(13.0f, true));
        g.drawText(text, box, juce::Justification::centred, false);
    } else if (hoverZone_ == Zone::edgeStart || hoverZone_ == Zone::edgeEnd) {
        for (const auto& b : blocks())
            if (std::abs(b.id - hoverSection_) < 1.0e-6) grip(hoverZone_ == Zone::edgeStart ? b.left : b.right);
    }
    // Lo jalado: una chincheta en cada golpe.
    for (const auto& pin : model_.data.pulled) {
        if (!model_.result) break;
        const float x = axis_.x(model_.toView(pin.at), width);
        g.setColour(colour::accentLine);
        g.fillEllipse(x - 4.5f, height - 12, 9, 9);
        g.fillRect(x - 0.8f, height - 24, 1.6f, 12.0f);
    }
}

// --- Menus contextuales ---

std::vector<MenuEntry> WaveformView::menuFor(juce::Point<float> p) const {
    std::vector<MenuEntry> out;
    if (!model_.hasGrid()) return out;
    const auto t = targetAt(p);
    const auto add = [&out](MenuAct act, const char* text, bool enabled = true, const char* group = "") {
        out.push_back({act, tx(text), enabled, tx(group)});
    };
    const auto metres = [&] {
        add(MenuAct::metre44, "4/4", true, "Cambiar compás…");
        add(MenuAct::metre34, "3/4", true, "Cambiar compás…");
        add(MenuAct::metre24, "2/4", true, "Cambiar compás…");
        add(MenuAct::metre68, "6/8", true, "Cambiar compás…");
    };
    const bool result = model_.result;
    const bool pinned = t.zone == Zone::hit && std::any_of(model_.data.pulled.begin(), model_.data.pulled.end(),
                                                           [&](const FlexPin& f) { return std::abs(f.at - t.hit) < 0.02; });
    if (t.zone == Zone::block || t.zone == Zone::edgeStart || t.zone == Zone::edgeEnd) {
        const SectionEntry* e = nullptr;
        for (const auto& s : model_.data.sections)
            if (!s.metre && std::abs(s.id - t.section) < 1.0e-6) e = &s;
        add(MenuAct::listenSection, "Escuchar");
        add(MenuAct::tempoSection, "Tempo…");
        if (e != nullptr && e->mode == 0) add(MenuAct::respect, "Respetar");
        else add(MenuAct::straighten, "Enderezar");
        add(MenuAct::steps, "Por pasos", e != nullptr && e->steps.size() > 1);
        add(MenuAct::removeSection, "Quitar");
        return out;
    }
    const bool selected = barsFrom_ > 0 && t.bar >= barsFrom_ && t.bar <= barsTo_;
    if (t.zone == Zone::handle || t.zone == Zone::lane || t.zone == Zone::ruler || selected) {
        add(MenuAct::listen, "Escuchar");
        add(MenuAct::align, "Alinear", result);
        add(MenuAct::tempo, "Cambiar tempo…");
        metres();
        add(MenuAct::makeSection, "Hacer sección");
        const bool fixed = t.line >= 0 && (model_.data.barLines[static_cast<std::size_t>(t.line)].pinned ||
                                           model_.data.barLines[static_cast<std::size_t>(t.line)].tapped);
        if (fixed) add(MenuAct::releaseBar, "Soltar");
        return out;
    }
    add(MenuAct::alignBeat, "Alinear a la rejilla", result);
    add(MenuAct::listenHere, "Escuchar aquí");
    if (pinned) add(MenuAct::release, "Soltar");
    // La unica correccion de un "1" corrido: este pulso es el 1, de aqui en adelante.
    if (oneShift(t.time) != 0) add(MenuAct::thisIsOne, "Este es el 1, de aquí en adelante");
    return out;
}

// Cuantos tiempos hay que mover el 1 para que caiga en el pulso mas cercano a `view` (0: ya lo es).
int WaveformView::oneShift(double view) const {
    if (!model_.hasGrid()) return 0;
    const double beat = std::round(model_.beatAt(view));
    const auto bar = model_.grid().barAt(model_.outputBeat(beat) + 0.001);
    const int k = static_cast<int>(std::llround(model_.outputBeat(beat) - bar.start));
    return k > bar.beats / 2 ? k - bar.beats : k;
}

// El "1" actual (segundos del original) junto a ese instante de la vista.
double WaveformView::lineBefore(double view) const {
    const double beat = std::round(model_.beatAt(view)) - oneShift(view);
    return model_.toSource(model_.timeAt(beat));
}

} // namespace pipoapp
