// Parte de Controller: tramos de otro tempo, compases distintos y el mapa de tempo de la salida.
#include <algorithm>
#include <cmath>

#include "Controller.h"

namespace pipoapp {
namespace {

int rounded(double bpm) { return juce::jlimit(40, 240, static_cast<int>(std::lround(bpm))); }

bool sameSection(const SectionChoice& c, const SectionEntry& e) {
    if (c.metre != e.metre || c.added != e.added) return false;
    return std::abs(c.id - e.id) < (e.metre ? 0.5 : e.added ? 1.0e-3 : 1.5);
}

// La decision guardada de un tramo, o una nueva.
SectionChoice& choiceFor(std::vector<SectionChoice>& list, const SectionEntry& entry) {
    for (auto& c : list)
        if (sameSection(c, entry)) return c;
    SectionChoice c;
    c.id = entry.id;
    c.metre = entry.metre;
    c.added = entry.added;
    c.mode = entry.mode;
    list.push_back(c);
    return list.back();
}

const SectionEntry* findEntry(const std::vector<SectionEntry>& list, double id, bool metre = false) {
    for (const auto& e : list)
        if (std::abs(e.id - id) < 1.0e-6 && e.metre == metre) return &e;
    for (const auto& e : list)
        if (std::abs(e.id - id) < 1.0e-6) return &e;
    return nullptr;
}

// Pulsos de la cancion que caben en un compas escrito (0: no encaja).
int beatsOfSign(int sign, double quartersPerBeat) {
    const double quarters = sign == static_cast<int>(pipo::Metre::fourFour) ? 4.0
                            : sign == static_cast<int>(pipo::Metre::threeFour) || sign == static_cast<int>(pipo::Metre::sixEight) ? 3.0
                            : sign == static_cast<int>(pipo::Metre::twoFour) ? 2.0 : 0.0;
    if (quarters <= 0 || quartersPerBeat <= 0) return 0;
    const double beats = quarters / quartersPerBeat;
    return std::abs(beats - std::round(beats)) < 0.01 ? static_cast<int>(std::lround(beats)) : 0;
}

struct Kept {
    double start = 0;
    int beats = 0;
    double length = 0;
};

} // namespace

void Controller::updateSections(const pipo::WarpPlan& plan, double target) {
    const auto base = beatsBase_;
    const auto& a = base->analysis;
    const int size = std::max(1, plan.beatsPerBar);
    const double offset = plan.leadBeats - plan.firstBeat; // pulso de salida = pulso del mapa + offset

    std::vector<double> raw;
    for (const auto& b : a.tracking.beats) raw.push_back(b.time);
    const auto beatTimes = pipo::TempoMap::fromBeatTimes(raw);

    // 1. Compases: todos de `size`, salvo los distintos que se conservan.
    std::vector<Kept> kept;
    for (const auto& e : state_.bars) {
        if (e.manual || e.action != 0 || e.issue.beats < 1 || e.issue.beats == size ||
            (e.issue.kind != pipo::BarIssue::Kind::shortBar && e.issue.kind != pipo::BarIssue::Kind::longBar))
            continue;
        for (const auto& c : state_.sectionChoices)
            if (c.metre && c.mode != 0 && std::abs(c.id - e.id) < 0.5)
                kept.push_back({e.issue.start + offset, e.issue.beats, static_cast<double>(e.issue.beats)});
    }
    // Compases escritos en los marcadores: agrupan los mismos pulsos de otra forma.
    int ending = size; // compas con el que sigue la cancion tras la ultima linea
    for (const auto& c : state_.sectionChoices) {
        const int beats = c.metre || c.removed || c.mode == 0 ? 0 : beatsOfSign(c.sign, state_.metre.quartersPerBeat);
        if (beats <= 0 || beats == size || c.from < 0) continue;
        const double start = a.map.beatAt(c.from) + offset;
        const bool toEnd = c.to >= 1.0e8;
        const double end = toEnd ? a.lastBeat + offset : a.map.beatAt(c.to) + offset;
        const double count = std::max(1.0, std::ceil((end - start) / beats - 0.25));
        kept.push_back({start, beats, count * beats});
        if (toEnd) ending = beats;
    }
    std::sort(kept.begin(), kept.end(), [](const Kept& x, const Kept& y) { return x.start < y.start; });
    pipo::TimeGrid metre;
    double cursor = 0;
    for (const auto& [start, beats, length] : kept) {
        const double at = cursor + std::round((start - cursor) / size) * size;
        if (at < cursor) continue;
        metre.append({at - cursor, target, size});
        metre.append({length, target, beats});
        cursor = at + length;
    }
    metre.append({0, target, ending});

    // 2. El tempo del original en cada compas de la salida.
    std::vector<pipo::BarTempo> bars;
    std::vector<double> starts; // pulso de salida de cada uno, y el final del ultimo
    for (long long n = 1; n < 100000; ++n) {
        const double from = metre.barStart(n), to = metre.barStart(n + 1);
        const double m0 = from - offset, m1 = to - offset;
        if (m0 > a.lastBeat - 0.5) break;
        if (m0 < a.firstBeat - 0.5) continue;
        const double seconds = beatTimes.timeAt(m1) - beatTimes.timeAt(m0);
        double evidence = 0;
        int count = 0;
        for (auto i = std::llround(m0); i < std::llround(m1); ++i)
            if (i >= 0 && i < static_cast<long long>(a.tracking.beats.size()))
                evidence += a.tracking.beats[static_cast<std::size_t>(i)].evidence, ++count;
        if (!(seconds > 0)) continue;
        bars.push_back({60.0 * (to - from) / seconds, static_cast<int>(std::llround(to - from)), count > 0 && evidence / count >= 0.35});
        if (starts.empty()) starts.push_back(from);
        starts.push_back(to);
    }
    state_.grid.time = metre;
    state_.barTempos = bars;
    state_.firstTempoBar = starts.empty() ? 1 : metre.barAt(starts.front() + 0.01).number;
    const int total = static_cast<int>(bars.size());
    const auto timeOfBar = [&](int i) { return a.map.timeAt(starts[static_cast<std::size_t>(i)] - offset); };
    const auto barAtTime = [&](double time) {
        const double beat = a.map.beatAt(time) + offset;
        int best = 0;
        for (int i = 1; i <= total; ++i)
            if (std::abs(starts[static_cast<std::size_t>(i)] - beat) < std::abs(starts[static_cast<std::size_t>(best)] - beat)) best = i;
        return best;
    };

    // 3. Tramos detectados y anadidos, con lo decidido sobre ellos.
    struct Found {
        SectionEntry entry;
        int first = 0, last = 0;
        SectionChoice choice;
    };
    std::vector<Found> found;
    const auto add = [&](SectionEntry e, const pipo::TempoRun& run, const SectionChoice& choice) {
        if (run.last <= run.first || !(run.natural > 0) || !(run.base > 0)) return;
        for (const auto& other : found)
            if (run.first < other.last && run.last > other.first) return;
        e.from = timeOfBar(run.first);
        e.to = timeOfBar(run.last);
        e.toEnd = run.last >= total;
        e.natural = run.natural;
        e.base = run.base;
        e.naturalAtTarget = run.natural / run.base * target;
        const int proposed = rounded(e.naturalAtTarget);
        e.bpm = choice.bpm > 0 ? choice.bpm : proposed;
        e.stretch = std::abs(run.base / run.natural - 1);
        e.mode = run.last - run.first < 2 && choice.mode == 2 ? 1 : choice.mode;
        e.sign = choice.sign;
        for (int i = run.first; i < run.last; ++i) {
            const auto& bar = bars[static_cast<std::size_t>(i)];
            e.steps.push_back(bar.reliable ? rounded(bar.bpm / run.base * target * e.bpm / proposed) : e.bpm);
        }
        found.push_back({std::move(e), run.first, run.last, choice});
    };
    if (total > 0) {
        for (const auto& c : state_.sectionChoices) {
            if (c.metre || !c.added || c.removed) continue;
            SectionEntry e;
            e.id = c.id;
            e.added = true;
            const int first = std::min(total - 1, barAtTime(c.from));
            add(e, pipo::measureRun(bars, first, std::max(first + 1, barAtTime(c.to))), c);
        }
        for (auto run : pipo::findTempoRuns(bars)) {
            SectionEntry e;
            e.id = timeOfBar(run.first);
            SectionChoice choice;
            choice.mode = state_.settings.respectChanges ? 1 : 0;
            for (const auto& c : state_.sectionChoices)
                if (sameSection(c, e)) choice = c;
            if (choice.removed) continue;
            if (choice.from >= 0 || choice.to >= 0) { // limites movidos
                const int first = std::min(total - 1, choice.from >= 0 ? barAtTime(choice.from) : run.first);
                const int last = std::max(first + 1, choice.to >= 0 ? barAtTime(choice.to) : run.last);
                run = pipo::measureRun(bars, first, last);
            }
            add(e, run, choice);
        }
    }
    std::sort(found.begin(), found.end(), [](const Found& x, const Found& y) { return x.first < y.first; });

    // 4. Mapa de salida: el destino, salvo en los tramos que se conservan.
    std::vector<double> tempo(static_cast<std::size_t>(total), target);
    double tail = target;
    bool changed = false;
    for (const auto& f : found) {
        if (f.entry.mode == 0) continue;
        for (int i = f.first; i < f.last; ++i)
            tempo[static_cast<std::size_t>(i)] = f.entry.mode == 2 ? f.entry.steps[static_cast<std::size_t>(i - f.first)] : f.entry.bpm;
        if (f.entry.toEnd) tail = tempo[static_cast<std::size_t>(f.last - 1)];
        changed = true;
    }
    if (changed) {
        pipo::TimeGrid made;
        const auto put = [&](double from, double beats, double bpm) {
            for (auto segment : metre.slice(from, beats)) {
                segment.bpm = bpm;
                made.append(segment);
            }
        };
        put(0, starts.front(), tempo.front()); // entrada y anacrusa, al tempo del primer compas
        for (int i = 0; i < total; ++i)
            put(starts[static_cast<std::size_t>(i)], starts[static_cast<std::size_t>(i + 1)] - starts[static_cast<std::size_t>(i)],
                tempo[static_cast<std::size_t>(i)]);
        put(starts.back(), size, tail);
        state_.grid.time = made;
    }

    std::vector<std::pair<int, int>> ranges;
    for (auto& f : found) {
        f.entry.fromBar = state_.grid.time.barAt(starts[static_cast<std::size_t>(f.first)]).number;
        f.entry.toBar = state_.grid.time.barAt(starts[static_cast<std::size_t>(f.last)]).number;
        ranges.push_back({static_cast<int>(std::llround(starts[static_cast<std::size_t>(f.first)] - offset)),
                          static_cast<int>(std::llround(starts[static_cast<std::size_t>(f.last)] - offset))});
        state_.sections.push_back(f.entry);
    }

    // 5. Compases distintos.
    for (const auto& e : state_.bars) {
        if (e.manual || e.action != 0 || e.issue.beats < 1 || e.issue.beats == size || e.issue.beats > 2 * size ||
            (e.issue.kind != pipo::BarIssue::Kind::shortBar && e.issue.kind != pipo::BarIssue::Kind::longBar))
            continue;
        SectionEntry m;
        m.id = e.id;
        m.metre = true;
        m.beats = e.issue.beats;
        m.from = e.issue.time;
        m.to = a.map.timeAt(e.issue.start + e.issue.beats);
        m.fromBar = state_.grid.time.barAt(e.issue.start + offset + 0.5).number;
        m.toBar = m.fromBar + 1;
        m.mode = state_.settings.respectChanges ? 1 : 0;
        for (const auto& c : state_.sectionChoices)
            if (c.metre && std::abs(c.id - e.id) < 0.5) m.mode = c.mode != 0 ? 1 : 0;
        state_.sections.push_back(m);
    }
    std::sort(state_.sections.begin(), state_.sections.end(),
              [](const SectionEntry& x, const SectionEntry& y) { return x.from < y.from; });

    // Dentro de los tramos el mapa sigue los pulsos, sin suavizar las esquinas.
    if (!ranges.empty()) {
        auto edited = std::make_shared<EditedBeats>(*base);
        pipo::followBeats(edited->analysis, ranges);
        state_.beats = edited;
    }
}

// --- Decisiones ---

void Controller::setSectionMode(double id, int mode) {
    if (mode < 0 || mode > 2) return;
    const std::lock_guard lock(mutex_);
    const auto* e = findEntry(state_.sections, id);
    if (e == nullptr) return;
    auto next = document();
    choiceFor(next.sectionChoices, *e).mode = mode;
    commit(next);
}

void Controller::setSectionBpm(double id, int bpm) {
    if (bpm != 0 && (bpm < 40 || bpm > 240)) return;
    const std::lock_guard lock(mutex_);
    const auto* e = findEntry(state_.sections, id);
    if (e == nullptr || e->metre) return;
    auto next = document();
    auto& c = choiceFor(next.sectionChoices, *e);
    c.bpm = bpm;
    if (c.mode == 0) c.mode = 1;
    commit(next);
}

void Controller::setAllSections(int mode) {
    if (mode < 0 || mode > 1) return;
    const std::lock_guard lock(mutex_);
    auto next = document();
    for (const auto& e : state_.sections) choiceFor(next.sectionChoices, e).mode = mode;
    commit(next);
}

namespace {
// Instante del original en el que empieza un compas de la salida.
std::optional<double> barTime(const Snapshot& s, long long number) {
    if (!s.beats || s.grid.time.empty()) return {};
    const double beat = s.grid.time.barStart(number) - s.grid.leadBeats + s.grid.firstBeat;
    return s.beats->analysis.map.timeAt(beat);
}
} // namespace

void Controller::addSection(long long fromBar, long long toBar) {
    const std::lock_guard lock(mutex_);
    const auto from = barTime(state_, fromBar), to = barTime(state_, toBar);
    if (!from || !to || toBar <= fromBar || !state_.song || *from >= state_.song->audio->duration() || *to <= 0) return;
    auto next = document();
    SectionChoice c;
    c.id = c.from = *from;
    c.to = *to;
    c.mode = 1;
    c.added = true;
    auto& list = next.sectionChoices;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const SectionChoice& x) { return x.added && std::abs(x.id - c.id) < 1.0e-3; }),
               list.end());
    list.push_back(c);
    commit(next);
}

void Controller::moveSection(double id, long long fromBar, long long toBar) {
    const std::lock_guard lock(mutex_);
    const auto* e = findEntry(state_.sections, id);
    const auto from = barTime(state_, fromBar), to = barTime(state_, toBar);
    if (e == nullptr || e->metre || !from || !to || toBar <= fromBar) return;
    auto next = document();
    auto& c = choiceFor(next.sectionChoices, *e);
    c.from = *from;
    c.to = *to;
    commit(next);
}

void Controller::makeSection(long long fromBar, long long toBar) {
    const std::lock_guard lock(mutex_);
    const auto from = barTime(state_, fromBar), to = barTime(state_, toBar);
    if (!from || !to || toBar <= fromBar || !state_.song || *from >= state_.song->audio->duration() || *to <= 0) return;
    auto next = document();
    auto& list = next.sectionChoices;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const SectionChoice& c) { return c.added && c.from < *to - 0.05 && c.to > *from + 0.05; }),
               list.end());
    SectionChoice c;
    c.id = c.from = *from;
    c.to = *to;
    c.mode = state_.settings.respectChanges ? 1 : 0;
    c.added = true;
    list.push_back(c);
    commit(next);
}

void Controller::resizeSection(double id, long long fromBar, long long toBar) {
    const std::lock_guard lock(mutex_);
    const auto* e = findEntry(state_.sections, id);
    const auto from = barTime(state_, fromBar), to = barTime(state_, toBar);
    if (e == nullptr || e->metre || !from || !to || toBar <= fromBar) return;
    auto next = document();
    auto& c = choiceFor(next.sectionChoices, *e);
    if (c.from >= 0 && std::abs(c.from - *from) < 1e-6 && std::abs(c.to - *to) < 1e-6) return;
    c.from = *from;
    c.to = *to;
    if (!c.added) c.bpm = 0;
    commit(next);
}

bool Controller::setMarker(double id, long long fromBar, long long toBar, int bpm, int sign) {
    if (bpm < 40 || bpm > 240 || sign < 0 || sign > 4 || fromBar < 1) return false;
    const std::lock_guard lock(mutex_);
    const auto from = barTime(state_, fromBar);
    if (!from || !state_.song || *from >= state_.song->audio->duration() || (toBar > 0 && toBar <= fromBar)) return false;
    const auto to = toBar > 0 ? barTime(state_, toBar) : std::optional<double>(1.0e9);
    if (!to) return false;
    auto next = document();
    auto& list = next.sectionChoices;
    const auto* e = findEntry(state_.sections, id);
    if (e != nullptr && !e->metre) {
        auto& c = choiceFor(list, *e);
        c.from = *from;
        c.to = *to;
        c.bpm = bpm;
        c.sign = sign;
        c.mode = 1;
    } else {
        // Un marcador nuevo acorta o sustituye a los puestos a mano que pise.
        for (auto& c : list)
            if (c.added && c.from < *from && c.to > *from + 0.05) c.to = *from;
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const SectionChoice& c) { return c.added && c.from >= *from - 0.05 && c.from < *to - 0.05; }),
                   list.end());
        SectionChoice c;
        c.id = c.from = *from;
        c.to = *to;
        c.bpm = bpm;
        c.sign = sign;
        c.mode = 1;
        c.added = true;
        list.push_back(c);
    }
    return commit(next);
}

void Controller::removeSection(double id) {
    const std::lock_guard lock(mutex_);
    const auto* e = findEntry(state_.sections, id);
    if (e == nullptr || e->metre) return;
    auto next = document();
    auto& c = choiceFor(next.sectionChoices, *e);
    if (c.added) next.sectionChoices.erase(next.sectionChoices.begin() + (&c - next.sectionChoices.data()));
    else c.removed = true;
    commit(next);
}

} // namespace pipoapp
