// Logica de la app sin interfaz: carga, analisis, procesado, exportacion y estado, en un hilo propio.
// La interfaz consulta `snapshot()` cuando cambia `revision()`; el hilo de trabajo nunca la llama.
#pragma once
#include <juce_core/juce_core.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "Edits.h"
#include "Lyrics.h"
#include "ModelStore.h"
#include "Transcriber.h"
#include "PreviewPlayer.h"
#include "pipo/BarFix.h"
#include "pipo/Conformer.h"
#include "pipo/Harmony.h"
#include "pipo/Metre.h"
#include "pipo/NeuralTracker.h"
#include "pipo/Sections.h"

namespace pipoapp {

enum class JobKind { none, load, analyse, retrack, stems, process, edit, exporting };

struct Settings {
    double targetBpm = 0;                        // 0: aun sin elegir
    int beatsPerBar = pipo::kAutoBeatsPerBar;    // automatico, 2, 3, 4, 6 u 8
    int downbeatOffset = 0;
    bool float32 = false;
    int metre = 0;             // 0: automatico; si no, pipo::Metre
    bool completeBars = true;  // "Completar compases"
    int countBars = 2;         // compases de cuenta antes de la cancion: 0, 1 o 2
    bool countClicks = false;  // los clics de la cuenta tambien en el archivo
    bool respectChanges = false; // "Respetar cambios": conservar los cambios de tempo (con enteros)
};

// Cambio de compases decidido o movido por la persona. `time` identifica la propuesta (o es el pulso
// elegido para un cambio propio, con `beats` > 0). Nada que toque el audio se aplica sin decidirlo.
struct BarChoice {
    double time = 0;
    int action = 0;       // 0 dejar igual, 1 recortar (o corregir la numeracion), 2 agrandar
    bool decided = true;  // false: solo se movio de sitio, sigue como propuesta
    double at = -1;       // segundos del pulso al que se movio (-1: donde se detecto)
    int beats = 0;        // tiempos que se quitan o ponen en un cambio propio
    bool operator==(const BarChoice&) const = default;
};
struct BarEntry {
    pipo::BarIssue issue;    // `start` y `time`: donde se aplicaria
    int action = 0, recommended = 0;
    bool chosen = false;     // decidido por la persona
    bool manual = false;     // cambio puesto por la persona, sin propuesta
    bool overlap = false;    // se pisa con otro: no se aplica
    double id = 0;           // para setBarAction y moveBarFix
};
// Que hacer con un tramo de otro tempo (o con un compas distinto).
enum class SectionMode { straighten = 0, keep = 1, steps = 2 }; // steps: un entero por compas
// Lo decidido por la persona sobre un tramo. Los instantes son segundos del original.
struct SectionChoice {
    double id = 0;              // instante detectado (o el del tramo anadido a mano)
    bool metre = false;         // compas distinto, no tempo
    double from = -1, to = -1;  // limites movidos (-1: los detectados)
    int mode = 0;               // SectionMode
    int bpm = 0;                // tempo elegido (0: el proporcional)
    bool added = false, removed = false;
    int sign = 0;               // compas escrito en un marcador (pipo::Metre; 0: el de la cancion)
    bool operator==(const SectionChoice&) const = default;
};
struct SectionEntry {
    double id = 0;
    bool metre = false, added = false, toEnd = false;
    double from = 0, to = 0;          // segundos del original, en lineas de compas
    long long fromBar = 0, toBar = 0; // numeros de compas de la salida: [fromBar, toBar)
    double natural = 0, base = 0;     // tempo del tramo y el de alrededor, en el original
    double naturalAtTarget = 0;       // el del tramo llevado a la escala del tempo destino
    int bpm = 0;                      // tempo entero que tendria al conservarlo
    std::vector<int> steps;           // uno por compas
    double stretch = 0;               // cuanto hay que estirarlo para enderezarlo (0.12 = 12 %)
    int mode = 0;
    int beats = 0;                    // compas distinto: pulsos que tiene
    int sign = 0;                     // compas puesto en un marcador (pipo::Metre; 0: ninguno)
};

// Lo que paso al jalar audio a la rejilla.
struct PullOutcome {
    enum class Result { done, already, noHit, tooMuch, unavailable };
    Result result = Result::unavailable;
    double stretch = 0; // 0.12 = 12 %
    int count = 0;      // golpes llevados a su linea
    double largestMs = 0; // el mayor desfase corregido
    double leastMs = 0;   // en una seleccion, a partir de cuanto se ha movido
};
// "Alinear" solo arregla desfases pequenos, hasta 100 ms (o un quinto de pulso). En un golpe elegido, desde 25 ms.
// En una seleccion, solo lo que esta claramente fuera para como toca esa cancion: mas que 9 de cada 10
// golpes, con 35 ms de minimo y 70 de maximo.
inline constexpr double kAlignLeast = 0.025, kAlignMost = 0.1, kBulkLeast = 0.035, kBulkTop = 0.07;
inline constexpr double kPullWarn = 0.15; // a partir de aqui se avisa

// Una linea de compas (un "1") tal como queda.
struct BarLine {
    double time = 0;      // segundos del original
    int beat = 0;         // pulso del mapa
    bool pinned = false;  // movida a mano: se puede soltar
    bool tapped = false;  // dentro de un pasaje marcado a mano
};

// Tiempos que anade (o quita, en negativo) un cambio aplicado.
int barDelta(const BarEntry& entry, int beatsPerBar);
struct Range {
    double from = 0, to = 0;
    bool operator==(const Range&) const = default;
};

struct SongData {
    juce::File file;
    std::shared_ptr<const pipo::AudioBuffer> audio;
    std::vector<float> low, high; // picos cada kPeakBlock muestras
    std::vector<double> onsets;   // ataques, para el iman
    std::vector<float> strength;  // fuerza de cada ataque
    static constexpr int kPeakBlock = 256;
};

struct AnalysisData {
    pipo::Analysis analysis;
    bool classic = false;     // sin red neuronal
    double referenceBpm = 0;  // BPM usado para elegir el nivel del pulso (0: ninguno)
    pipo::Accents accents;
    pipo::MetreEstimate metre; // la estimacion automatica
};

struct ResultData {
    std::shared_ptr<const pipo::AudioBuffer> audio;
    pipo::WarpPlan plan;
    std::optional<pipo::Verification> verification;
    juce::Array<juce::File> files; // cancion y stems, listos para arrastrar
    juce::StringArray stemsUsed;
    std::size_t clipped = 0;
    bool float32 = false;
    std::vector<float> low, high; // picos de la cancion resultante
    TimeMapping mapping;          // original <-> resultado
    std::vector<pipo::Piece> pieces; // compases completados y cuenta (vacio: sin cambios)
    int countBeats = 0;              // pulsos de la cuenta de entrada
    pipo::TimeGrid grid;             // tempo y compas de este audio (con empalmes, cuenta y recortes)
};

// Rejilla de compases sobre el original: el beat `firstBeat` del mapa abre un compas.
struct Grid {
    double firstBeat = 0, leadBeats = 0;
    int beatsPerBar = 4;
    pipo::TimeGrid time; // tempo y compas de la salida, sin recortes
};

// Trabajo de letra en curso (aparte del tempo; se puede seguir trabajando mientras tanto).
enum class LyricsJob { none, downloading, installing, waiting, transcribing };

struct Snapshot {
    JobKind busy = JobKind::none;
    juce::String error;      // ultimo error, en español
    juce::String notice;     // aviso informativo (motor clasico, etc.)
    juce::File songFile;     // puede no existir
    juce::Array<juce::File> stems;
    Settings settings;
    std::shared_ptr<const SongData> song;
    std::shared_ptr<const AnalysisData> analysis;
    std::shared_ptr<const ResultData> result;
    std::shared_ptr<const EditedBeats> beats; // analisis con las correcciones del usuario
    BeatEdits beatEdits;
    std::vector<ClipOp> clips;
    bool canUndo = false, canRedo = false;
    Grid grid;
    std::vector<BarLine> barLines;
    juce::String undoName, redoName; // que se deshace o rehace
    std::shared_ptr<const EditedBeats> plainBeats; // `beats` sin lo jalado a la rejilla
    std::vector<FlexPin> pulled;  // audio jalado que esta aplicado
    int lost = 0;                 // correcciones de la persona que ya no se pueden mantener
    // Para numerar: (pulso de salida sin cuenta, pulsos que se anaden o quitan desde ahi).
    std::vector<std::pair<double, double>> shifts;
    // Tempo de cada compas (para ver como queda un tramo al moverle un borde); el primero es `firstTempoBar`.
    std::vector<pipo::BarTempo> barTempos;
    long long firstTempoBar = 1;
    std::vector<BarEntry> bars;
    std::vector<BarChoice> barChoices;
    std::vector<Range> dismissed; // avisos marcados "Esta bien" (segundos del original)
    std::vector<SectionChoice> sectionChoices;
    pipo::MetreEstimate metre;    // con la eleccion de la persona
    std::vector<SectionEntry> sections;
    std::vector<pipo::Recount> recounts;          // tramos en los que se volvio a contar
    std::vector<std::pair<double, double>> unsure; // tramos sin pruebas suficientes (segundos)
    std::shared_ptr<const pipo::Harmony> harmony;
    std::shared_ptr<const std::vector<pipo::Chord>> chords; // ajustados a los pulsos (segundos del original)
    bool harmonyBusy = false;
    int transpose = 0, capo = 0; // solo para mostrar acordes
    std::shared_ptr<const Lyrics> lyrics; // puede faltar
    LyricsJob lyricsJob = LyricsJob::none;
    juce::String lyricsError, lyricsNotice;
    bool lyricsModel = false;       // la IA de letra esta descargada
    bool lyricsAvailable = false;   // esta version puede sacar la letra
    juce::int64 lyricsPartial = 0;  // bytes de una descarga a medias
};

// Una linea de la letra donde suena en la vista: puede salir dos veces (tramo repetido) o ninguna (cortado).
struct ViewWord {
    int word = 0; // indice en la linea
    double start = 0, end = 0;
};
struct ViewLine {
    int line = 0;
    double start = 0, end = 0;
    std::vector<ViewWord> words; // solo las que suenan aqui
};
std::vector<ViewLine> viewLyrics(const Snapshot& snapshot, bool result); // ordenadas por inicio
int viewLineAt(const std::vector<ViewLine>& lines, double time);         // indice en `lines`, o -1

// Numeracion unica de compases: la del DAW para el resultado actual (el compas 1 es el principio del
// archivo exportado, con la entrada de conteo). Todo lo que se ensena pasa por aqui.
long long barNumberAt(const Snapshot& snapshot, double sourceTime);
long long shownBar(const Snapshot& snapshot, long long plainBar); // de los compases sin cuenta a los que se ven
long long plainBar(const Snapshot& snapshot, long long shown);

// Instante del original en que empieza un compas (sin contar la entrada).
std::optional<double> barSourceTime(const Snapshot& snapshot, long long plainBar);
// Tempo entero que tendria el tramo de compases [from, to) (sin contar la entrada); 0 si no se sabe.
int tempoOfBars(const Snapshot& snapshot, long long fromBar, long long toBar);
// "87.3" (compas.tiempo, con la numeracion que se ve) de un instante del original, y al reves.
juce::String positionText(const Snapshot& snapshot, double sourceTime);
std::optional<double> positionTime(const Snapshot& snapshot, const juce::String& text);

// Acordes en el tiempo de la vista (en el resultado siguen al mapa y a los cortes).
std::vector<pipo::Chord> viewChords(const Snapshot& snapshot, bool result);

class Controller {
public:
    struct Config {
        juce::File model;      // beat_this.onnx; si falta se usa el motor clasico
        juce::File dataFolder; // carpeta persistente para los resultados
        // Letra. Las pruebas cambian el transcriptor, el modelo y el espacio libre.
        TranscriberFactory transcriber = {};
        ModelSpec lyricsModel = ModelSpec::lyrics();
        ModelStore::FreeSpace freeSpace = {};
        // Las pruebas pueden dar un detector con pulsos exactos.
        std::function<std::unique_ptr<pipo::BeatTracker>()> tracker = {};
    };
    explicit Controller(Config config);
    ~Controller(); // cancela y espera al hilo de trabajo

    void loadSong(const juce::File& file);
    void analyse(); // reintentar tras cancelar
    void addStems(const juce::Array<juce::File>& files);
    void clearStems();
    bool setTargetBpm(double bpm); // false si esta fuera de 40..240
    void setBeatsPerBar(int beats);
    void shiftDownbeat(int beats);
    void setFloat32(bool use);
    void setMetre(int metre); // 0: automatico
    void setCompleteBars(bool on);
    void setCountIn(int bars); // 0, 1 o 2 compases
    void setSectionMode(double id, int mode);
    void setSectionBpm(double id, int bpm);       // 0: el proporcional
    void setAllSections(int mode);                // 0 enderezar todo, 1 conservar todo
    void addSection(long long fromBar, long long toBar); // compases de la salida: [from, to)
    void moveSection(double id, long long fromBar, long long toBar);
    void removeSection(double id);
    // Marcador de tempo y compas: desde el compas `fromBar` hasta `toBar` (sin contar la entrada;
    // toBar <= 0: hasta el final). `id` de un tramo que ya existe, o negativo para uno nuevo.
    bool setMarker(double id, long long fromBar, long long toBar, int bpm, int sign);
    // "Hacer seccion": tramo nuevo en esos compases, respetado o enderezado segun la opcion general.
    void makeSection(long long fromBar, long long toBar);
    // Mueve los bordes de un tramo; el tempo se vuelve a ajustar a lo que dura (salvo marcadores con tempo).
    void resizeSection(double id, long long fromBar, long long toBar);
    // Jalar audio. `hit`: golpe del original; `target`: segundos del resultado donde debe sonar.
    PullOutcome pullHit(double hit, double target, double unitBeats, bool snapped);
    // Lleva a su linea el golpe claro de cada compas de [from, to) (segundos del resultado).
    PullOutcome alignBars(double from, double to, double unitBeats);
    // Lleva el golpe claro junto a la linea (de esa unidad) mas cercana a `at` (segundos del resultado).
    PullOutcome alignAt(double at, double unitBeats);
    bool releasePull(double hit);
    void restoreRemovedLyrics(); // vuelve a poner las lineas quitadas por repetidas
    void setCountClicks(bool on);
    void setBarAction(double id, int action);       // en un cambio propio, 0 lo quita
    void acceptAllBars();                            // acepta las propuestas pendientes (se deshace de una vez)
    void moveBarFix(double id, int beat);            // lleva un cambio a otro pulso
    void addBarFix(int beat, int action, int beats); // recortar o agrandar en un pulso elegido
    void dismissDoubt(double from, double to);
    void setDisplayShift(int transpose, int capo);
    // Con `keepView` no cambia sola a la vista Resultado (procesado automatico tras una correccion).
    void process(bool keepView = false);

    // "Tempo fijo" o "Respetar cambios": gobierna todos los tramos; luego cada uno se puede cambiar.
    void setRespectChanges(bool respect);
    void dismissDoubts(const std::vector<std::pair<double, double>>& ranges);

    // Correccion por compases. `line` es el instante actual de un "1" (ver Snapshot::barLines).
    bool moveBar(double line, double time);
    bool releaseBar(double line);                      // quita lo movido o marcado a mano ahi
    bool shiftBar(double line, int beats, bool onward); // el "1" esta un tiempo despues (+1) o antes (-1)
    bool recountBar(double line, int beats);            // aqui falta (+1) o sobra (-1) un tiempo
    bool applyTaps(const std::vector<double>& lines);   // los "1" marcados a mano
    TapFit fitTaps(const std::vector<double>& taps) const;
    std::pair<double, double> barLimits(double line) const; // hasta donde se puede mover
    double magnetBar(double time, double window) const;
    std::vector<double> strongHits(double from, double to) const;
    // Sin stems, `destination` es el archivo; con stems, una carpeta.
    void exportTo(const juce::File& destination);
    void cancel();

    // Correccion de beats (indices del mapa editado, tiempos del original).
    bool moveBeat(int index, double time);
    bool addBeat(double time);
    bool deleteBeat(int index);
    bool resetBeat(int index);
    void setOne(int index);
    void resetBeats();
    double snapToOnset(double time, double window) const; // el mismo instante si no hay ataque cerca

    // Recortes del resultado, en beats del resultado.
    bool addClip(const ClipOp& op);

    void undo();
    void redo();
    void restoreAll(); // quita correcciones, recortes y ajustes de compas

    void markDragged(); // los archivos arrastrados a un DAW no se borran

    // Letra. Nada de esto ocurre sin que la persona lo pida; solo la descarga usa la red.
    void downloadLyricsModel(bool restart = false);
    void useLyricsModelFile(const juce::File& file);
    void removeLyricsModel();
    void transcribe();
    void cancelLyrics();
    bool lyricsModelReady() const { return models_.ready(); }
    juce::File lyricsModelFile() const { return models_.file(); }
    double lyricsProgress() const { return lyricsProgress_; }
    bool pasteLyrics(const juce::String& text); // false si no hay nada que alinear
    bool editLyricLine(int line, const juce::String& text);
    bool splitLyricLine(int line, int firstWordOfSecond);
    bool joinLyricLine(int line);
    bool deleteLyricLine(int line);
    bool shiftLyrics(int line, double seconds); // line < 0: toda la letra
    bool setLyricLineStart(int line, double sourceTime);
    void clearLyrics();

    Snapshot snapshot() const;
    std::uint64_t revision() const { return revision_; }
    double progress() const { return progress_; }
    bool waitForIdle(int milliseconds) const;

    juce::String saveState() const;
    void restoreState(const juce::String& xml);

    PreviewPlayer& player() { return player_; }
    juce::File rendersFolder() const { return config_.dataFolder.getChildFile("renders"); }
    const Config& config() const { return config_; }
    int networkRuns() const { return networkRuns_; }

    static double suggestedBpm(const AnalysisData& analysis);
    static juce::String outputName(const juce::File& source, double bpm);
    static bool isAudioFile(const juce::File& file);

private:
    struct Cache; // activaciones de la red para la cancion cargada
    struct Base;  // resultado sin recortes, para no volver a estirar al editar
    struct Document { // lo que se puede deshacer
        double targetBpm = 0;
        int beatsPerBar = pipo::kAutoBeatsPerBar, downbeatOffset = 0;
        BeatEdits beats;
        std::vector<ClipOp> clips;
        juce::Array<juce::File> stems;
        int metre = 0;
        bool completeBars = true;
        int countBars = 2;
        bool countClicks = false;
        std::vector<BarChoice> barChoices;
        std::vector<SectionChoice> sectionChoices;
        std::vector<Range> dismissed;
        std::shared_ptr<const Lyrics> lyrics; // inmutable: cada cambio crea otra
        bool respectChanges = false;
        bool operator==(const Document&) const = default;
    };
    class CachedModel;
    struct Task {
        JobKind kind = JobKind::none;
        juce::File file;
        juce::Array<juce::File> files;
    };

    void post(Task task);          // cancela lo que haya y encola (con mutex_ tomado)
    void startSong(const juce::File& file); // con mutex_ tomado
    void dropResult();             // con mutex_ tomado
    Document document() const;     // con mutex_ tomado
    // Cambia el documento (con mutex_ tomado): historial, mapa, rejilla y resultado.
    bool commit(const Document& next, bool remember = true);
    static juce::String describe(const Document& before, const Document& after);
    bool addBarEdit(const BarEdit& edit);          // con mutex_ tomado
    void applyBars(const pipo::WarpPlan& plan);    // con mutex_ tomado: lineas de compas y correcciones
    void applyPulls(const pipo::WarpPlan& plan);   // con mutex_ tomado: lo jalado a la rejilla
    void predictShifts(const pipo::WarpPlan& plan); // con mutex_ tomado: entrada y compases completados
    void rebuild(const Document& doc); // con mutex_ tomado; lanza si las correcciones no valen
    juce::String timingKey() const;    // con mutex_ tomado
    void refreshResult();              // con mutex_ tomado
    void publishPreview();         // con mutex_ tomado
    void updateGrid();             // con mutex_ tomado: plan, compases, tramos y mapa de salida
    void updateSections(const pipo::WarpPlan& plan, double target); // con mutex_ tomado
    void updateBeats();            // con mutex_ tomado: correcciones, compases y compas elegido
    void snapChords();             // con mutex_ tomado
    void requestHarmony();         // con mutex_ tomado
    void runHarmony();
    void runLyrics();
    void postLyrics(LyricsJob job, juce::File file, bool restart); // con mutex_ tomado
    void stopLyrics();                                              // con mutex_ tomado
    template <typename Change> bool changeLyrics(Change&& change);
    bool needsRetrack() const;     // con mutex_ tomado
    void changed() { ++revision_; }
    void run();
    void execute(const Task& task, const pipo::Job& job);
    void doLoad(const juce::File& file, const pipo::Job& job);
    void doAnalyse(const pipo::Job& job);
    void doStems(const juce::Array<juce::File>& added, const pipo::Job& job);
    void doProcess(const pipo::Job& job);
    void doExport(const juce::File& destination, const pipo::Job& job);
    std::shared_ptr<const pipo::AudioBuffer> readAudio(const juce::File& file, const pipo::Job& job) const;

    const Config config_;
    const juce::File cacheFolder_;
    PreviewPlayer player_;

    mutable std::mutex mutex_;
    mutable std::condition_variable wake_, idle_;
    Snapshot state_;
    std::vector<Document> undo_, redo_;
    bool keepView_ = false;
    std::shared_ptr<const Base> base_;
    std::shared_ptr<const EditedBeats> beatsBase_; // sin ajustar a los tramos
    std::optional<pipo::WarpPlan> plan_;           // el que corresponde al estado actual
    juce::File lastRender_;
    bool dragged_ = false;
    std::shared_ptr<Cache> cache_;
    std::optional<Task> pending_;
    JobKind running_ = JobKind::none;
    std::shared_ptr<std::atomic<bool>> cancel_;
    bool quit_ = false;

    std::condition_variable harmonyWake_;
    std::shared_ptr<const SongData> harmonyPending_;
    std::shared_ptr<std::atomic<bool>> harmonyCancel_;
    bool harmonyRunning_ = false;

    struct LyricsTask {
        LyricsJob kind = LyricsJob::none;
        juce::File file;
        bool restart = false;
        std::shared_ptr<const SongData> song;
    };
    const ModelStore models_;
    Connection connection_;
    std::condition_variable lyricsWake_;
    std::optional<LyricsTask> lyricsPending_;
    std::shared_ptr<std::atomic<bool>> lyricsCancel_;
    bool lyricsRunning_ = false;
    std::atomic<double> lyricsProgress_{0};

    std::atomic<std::uint64_t> revision_{1};
    std::atomic<double> progress_{0};
    std::atomic<int> networkRuns_{0};
    std::thread worker_, harmonyThread_, lyricsThread_; // ultimos miembros
};

} // namespace pipoapp
