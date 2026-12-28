// Forma de onda editable sobre la rejilla de tempo, y curva de tempo con el mismo eje.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "Controller.h"
#include "Panel.h"

namespace pipoapp {

constexpr int kRuler = 32;                 // tiradores de los compases
constexpr int kLaneH = 22;                 // linea de tempo y compas, bajo los numeros
constexpr int kTop = kRuler + kLaneH;      // donde empieza la onda
constexpr int kHandleY = kTop + 13;        // tiradores de los pulsos

// Lo que ofrece un menu contextual.
enum class MenuAct {
    alignBeat = 1, listenHere, release, thisIsOne,
    listen, align, tempo, metre44, metre34, metre24, metre68, makeSection, releaseBar,
    listenSection, tempoSection, respect, straighten, steps, removeSection
};
struct MenuEntry {
    MenuAct act;
    juce::String text;
    bool enabled = true;
    juce::String group; // submenu
};

struct TimeAxis {
    double start = 0, length = 1, duration = 1;
    double clampedLength(double l) const { return juce::jlimit(juce::jmin(1.0, duration), juce::jmax(0.001, duration), l); }
    void set(double newStart, double newLength) {
        length = clampedLength(newLength);
        start = juce::jlimit(0.0, juce::jmax(0.0, duration - length), newStart);
    }
    void zoom(double factor, double around) {
        const double share = (around - start) / length;
        const double newLength = clampedLength(length * factor);
        set(around - share * newLength, newLength);
    }
    float x(double time, int width) const { return static_cast<float>((time - start) / length * width); }
    double time(float x, int width) const { return start + length * x / juce::jmax(1, width); }
};

enum class GridKind { bar = 1, quarter, eighth, sixteenth, triplet };

// Lo que se ve: el original (beats desiguales) o el resultado (rejilla exacta).
struct ViewModel {
    Snapshot data;
    bool result = false;

    bool hasSong() const { return data.song != nullptr; }
    bool hasGrid() const { return result ? data.result != nullptr : data.beats != nullptr; }
    double duration() const;
    double beatAt(double time) const;
    double timeAt(double beat) const;
    int beatsPerBar() const;
    bool isDownbeat(double beat) const;
    long long barNumber(double beat) const;
    // Mapa de compas de lo que se ve, y pulso de la salida que corresponde a un pulso de la vista.
    pipo::TimeGrid grid() const;
    double outputBeat(double beat) const { return result ? beat : beat - data.grid.firstBeat + data.grid.leadBeats; }
    double floorBeat(double beat, GridKind kind) const; // division de la rejilla en ese pulso o antes
    // 6/8 contado en dos: el tiempo es una negra con puntillo.
    bool dotted() const { return data.metre.metre == pipo::Metre::sixEight && beatsPerBar() == 2; }
    double unitBeats(GridKind kind) const;     // tamano de la division elegida, en beats
    double snapBeat(double beat, GridKind kind) const;
    double toView(double sourceTime) const;    // instante del original en esta vista
    double toSource(double viewTime) const;
};

// Acordes alineados con la onda. Clic para ir al acorde.
class ChordLane : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit ChordLane(TimeAxis& axis) : axis_(axis) {
        setTitle(juce::String::fromUTF8("Línea de acordes"));
        setTooltip("Clic para ir al acorde");
    }
    std::function<void(double)> onSeek;
    void setData(const ViewModel& model, bool latin, bool simple);
    void setTime(double viewTime);
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    int at(double time) const;
    TimeAxis& axis_;
    ViewModel model_;
    std::vector<pipo::Chord> chords_;
    bool latin_ = true;
    double time_ = 0;
    int now_ = -1;
};

// Letra bajo los acordes, alineada con la onda. Clic para ir a la linea.
class LyricLane : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit LyricLane(TimeAxis& axis) : axis_(axis) {
        setTitle(juce::String::fromUTF8("Línea de la letra"));
        setTooltip("Clic para ir a esa parte de la letra");
    }
    std::function<void(double)> onSeek;
    void setData(const ViewModel& model);
    void setTime(double viewTime);
    bool hasLines() const { return !lines_.empty(); }
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    TimeAxis& axis_;
    std::shared_ptr<const Lyrics> lyrics_;
    std::vector<ViewLine> lines_;
    double time_ = 0;
    int now_ = -1, word_ = -1;
};

class WaveformView : public juce::Component, public juce::TooltipClient {
public:
    WaveformView(TimeAxis& axis);

    std::function<void(double)> onSeek;               // instante de la vista
    std::function<void()> onAxisChanged, onSelectionChanged;
    std::function<void(int, double)> onMoveMarker;
    std::function<void(double)> onAddMarker;
    std::function<void(int)> onDeleteMarker, onResetMarker, onSetOne;
    std::function<void()> onDeleteSelection;
    std::function<void()> onWarningClicked;
    std::function<void(double, int)> onMoveBarFix;   // (id del cambio, pulso)
    std::function<void(int, int, int)> onAddBarFix;  // (pulso, 1 recortar / 2 agrandar, tiempos)
    juce::PopupMenu barFixMenu(int beat, int action); // "1 tiempo", "2 tiempos"...
    std::vector<std::pair<juce::Rectangle<float>, double>> barTags() const { return tags_; }
    std::function<double(double, double)> snapToOnset; // (instante, ventana)

    // Correccion por compases. Los instantes son segundos del original; `line` indice en barLines.
    std::function<void(double, double)> onMoveBar;          // (instante del "1", donde se suelta)
    // Compases elegidos (numeracion sin contar la entrada) y lo que se hace con las secciones y golpes.
    std::function<void()> onBarSelection;
    std::function<void(double, long long, long long)> onSectionRange; // (id, desde, hasta)
    std::function<void(double, double, bool)> onPull;        // (golpe del original, sitio de la vista, a la rejilla)
    std::function<void(juce::Point<float>)> onContext;       // boton derecho o Ctrl + clic
    std::function<void(long long)> onLaneDouble;             // doble clic en la linea de tempo
    std::function<void()> onArrangeKey;                      // tecla A: alinear donde esta el cursor

    enum class Zone { none, handle, ruler, lane, hit, edgeStart, edgeEnd, block, body };
    struct Target {
        Zone zone = Zone::none;
        double time = 0;      // segundos de la vista
        long long bar = 1;
        int line = -1;        // tirador de compas
        double section = 0;   // id de la seccion
        double hit = 0;       // golpe del original
    };
    struct Block {
        double id = 0;
        long long from = 0, to = 0;
        float left = 0, right = 0;
        bool dim = false, added = false;
        juce::String text;
    };
    Target targetAt(juce::Point<float> p) const;
    std::vector<Block> blocks() const;
    juce::Rectangle<float> sectionBox(double id) const;
    std::vector<MenuEntry> menuFor(juce::Point<float> p) const;
    void selectBars(long long from, long long to); // los dos incluidos
    void clearBars();
    std::optional<std::pair<long long, long long>> barSelection() const; // [desde, hasta)
    juce::Rectangle<float> barSelectionBox() const;
    double barView(long long plain) const;
    long long barAtView(double time) const;
    long long lastBar() const;
    void previewSection(double id, long long from, long long to); // a medio arrastrar
    juce::String sectionDragText() const;
    std::vector<double> pullableHits() const; // golpes que se pueden jalar ahora
    void previewPull(double hitSource, double targetView);
    juce::String offsetText(double hitSource) const;
    double nearestLine(double view, double unit) const;
    void setPullUnit(double beats) { pullUnit_ = beats; overlay_.repaint(); }
    double pullUnit() const { return pullUnit_; }
    int oneShift(double view) const;
    double lineBefore(double view) const;
    std::function<std::pair<double, double>(double)> barLimits;
    std::function<double(double, double)> magnetBar;         // (instante, ventana)
    std::function<std::vector<double>(double, double)> strongHits;
    juce::Rectangle<float> barHandle(int line) const;        // vacio si ese "1" no tiene tirador a la vista
    void selectBar(int line);
    int selectedBar() const { return selectedBar_; }
    void previewBarDrag(int line, double sourceTime);        // a medio arrastrar (tambien para las capturas)
    bool draggingBar() const { return barDrag_ >= 0; }
    void setShowBeats(bool show);                            // "Ver pulsos"
    bool showBeats() const { return showBeats_; }
    void setGain(float gain);                                // alto de la onda: solo cambia el dibujo
    float gain() const { return gain_; }
    void setHighlight(double fromView, double toView);       // el sitio que se esta escuchando
    std::pair<double, double> highlight() const { return {highlightFrom_, highlightTo_}; }
    void setProposal(std::vector<double> sourceTimes);       // "1" propuestos al marcar a mano
    juce::String getTooltip() override;
    void mouseExit(const juce::MouseEvent&) override;

    void setModel(const ViewModel& model);
    const ViewModel& model() const { return model_; }
    void axisChanged();
    void setPlayhead(double viewTime);
    void setGrid(GridKind kind);
    void setMagnet(bool on) { magnet_ = on; }

    int selectedMarker() const; // indice en el mapa, o -1
    void selectMarker(int index);
    bool hasSelection() const { return selectionTo_ > selectionFrom_; }
    std::pair<double, double> selection() const { return {selectionFrom_, selectionTo_}; } // beats del resultado
    void select(double fromBeat, double toBeat);
    void previewDrag(int index, double time); // marcador a medio mover (tambien para las capturas)

    bool markersVisible() const; // caben los tiradores
    void resized() override;
    void paint(juce::Graphics&) override {}
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void mouseMagnify(const juce::MouseEvent& e, float scale) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void focusGained(FocusChangeType) override { overlay_.repaint(); }
    void focusLost(FocusChangeType) override { overlay_.repaint(); }

private:
    struct Layer : juce::Component {
        std::function<void(juce::Graphics&)> draw;
        void paint(juce::Graphics& g) override { draw(g); }
    };
    void paintContent(juce::Graphics& g);
    void paintOverlay(juce::Graphics& g);
    void paintGrid(juce::Graphics& g);
    void paintDoubts(juce::Graphics& g);
    void paintBarTags(juce::Graphics& g);
    void paintWave(juce::Graphics& g);
    void paintMarkers(juce::Graphics& g);
    void paintHandles(juce::Graphics& g);
    void drawHandle(juce::Graphics& g, float x, long long number, bool active, bool pinned) const;
    void paintBarDrag(juce::Graphics& g);
    void paintLane(juce::Graphics& g);
    void paintArrangeOverlay(juce::Graphics& g);
    void paintPull(juce::Graphics& g);
    void dragSection(juce::Point<float> p);
    long long barLineNear(double time) const;
    std::optional<double> hitAt(juce::Point<float> p) const;
    double lineView(int line) const;          // instante en esta vista
    long long lineNumber(int line) const;
    int handleStep() const;                   // cada cuantos compases hay tirador
    int barHandleAt(juce::Point<float> p) const;
    int barLineAt(juce::Point<float> p) const; // sobre la linea, fuera del tirador
    int barContaining(double viewTime) const;
    double barDragTime(float x, bool free) const;
    void drawMarker(juce::Graphics& g, float x, bool fixed, bool one, bool selected) const;
    int markerAt(juce::Point<float> p) const;
    double dragTimeAt(float x) const;
    void showMenu(double time, int marker);
    void changedSelection();

    TimeAxis& axis_;
    ViewModel model_;
    Layer content_, overlay_;
    GridKind grid_ = GridKind::quarter;
    bool magnet_ = true, dragging_ = false, selecting_ = false;
    double playhead_ = 0, selectedTime_ = -1, dragTime_ = 0, anchorBeat_ = 0;
    double selectionFrom_ = 0, selectionTo_ = 0;
    int dragIndex_ = -1;
    std::vector<std::pair<juce::Rectangle<float>, double>> tags_; // etiquetas que se pueden arrastrar
    double tagId_ = -1;  // la que se esta moviendo
    int tagBeat_ = -1;
    float playheadX_ = -10;
    bool showBeats_ = false, barMoved_ = false;
    int barDrag_ = -1, barClick_ = -1, hoverBar_ = -1, selectedBar_ = -1;
    double barDragTo_ = 0; // segundos del original
    std::pair<double, double> barRange_{0, 0};
    float gain_ = 1.0f;
    double highlightFrom_ = 0, highlightTo_ = 0;
    std::vector<double> proposal_;
    long long barsFrom_ = 0, barsTo_ = 0, barAnchor_ = 0;
    bool barSelecting_ = false;
    Zone hoverZone_ = Zone::none, edge_ = Zone::none;
    double hoverSection_ = 0, edgeId_ = 0;
    long long edgeFrom_ = 0, edgeTo_ = 0, grabFrom_ = 0, grabTo_ = 0, grabBar_ = 0;
    bool edgeMoved_ = false, pulling_ = false, pullMoved_ = false;
    double pullHit_ = 0, pullTo_ = 0, pullUnit_ = 1;
    std::optional<double> hoverHit_;
};

class TempoView : public juce::Component {
public:
    explicit TempoView(TimeAxis& axis) : axis_(axis) {
        setTitle("Curva de tempo");
        setDescription("Tempo a lo largo del tiempo");
    }
    std::function<void(double)> onSeek;
    void setModel(const ViewModel& model) {
        model_ = model;
        repaint();
    }
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override {
        if (model_.hasSong() && onSeek) onSeek(juce::jlimit(0.0, axis_.duration, axis_.time(e.position.x, getWidth())));
    }

private:
    TimeAxis& axis_;
    ViewModel model_;
};

} // namespace pipoapp
