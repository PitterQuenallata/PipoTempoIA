#include "Review.h"

#include <algorithm>
#include <cmath>

#include "Export.h"
#include "Panel.h"
#include "Text.h"

namespace pipoapp {
namespace {

using Kind = ReviewItem::Kind;

juce::String beatsText(int n) { return juce::String(n) + (n == 1 ? " tiempo" : " tiempos"); }

ReviewAction action(const char* text, const char* name, ReviewAct act, double id = 0, int value = 0) {
    return {tx(text), tx(name), act, id, value, {}};
}

ReviewAction okAction(const std::vector<std::pair<double, double>>& ranges) {
    auto a = action("Está bien", "Ya lo comprobé: quitar este aviso", ReviewAct::dismiss);
    a.ranges = ranges;
    return a;
}

ReviewItem doubtItem(const Doubt& d) {
    ReviewItem item;
    item.from = d.from;
    item.to = d.to;
    item.key = "duda " + juce::String(d.from, 2);
    if (d.count) {
        item.kind = Kind::count;
        item.title = tx("No está claro cuántos compases hay");
        item.detail = tx("Escúchalo. Si va mal, marca el 1 a mano.");
        item.primary = action("Marcar a mano", "Marcar el 1 a mano en este pasaje", ReviewAct::tap);
        item.more.push_back(okAction({{d.from, d.to}}));
    } else {
        item.kind = Kind::weak;
        item.title = d.bar ? tx("Aquí el compás suena raro") : tx("Aquí casi no se oye el pulso");
        item.detail = tx("Suele estar bien. Compruébalo con el metrónomo.");
        item.primary = okAction({{d.from, d.to}});
        item.more.push_back(action("Marcar a mano", "Marcar el 1 a mano en este pasaje", ReviewAct::tap));
    }
    return item;
}

// "Antes" y "Despues": lo mismo en la cancion original y en el resultado.
void addBoth(const Snapshot& s, ReviewItem& item) {
    item.more.push_back(action("Oír antes", "Escuchar la canción original aquí", ReviewAct::before));
    if (s.result) item.more.push_back(action("Oír después", "Escuchar el resultado aquí", ReviewAct::after));
}

ReviewItem sectionItem(const Snapshot& s, const SectionEntry& e, double target) {
    ReviewItem item;
    item.kind = Kind::tempo;
    item.from = e.from;
    item.to = e.to;
    item.key = "tramo " + juce::String(e.id, 3);
    const bool slower = e.natural < e.base, lasting = static_cast<int>(e.steps.size()) >= 8;
    const bool dynamic = slower && !lasting && !e.toEnd && !e.added; // frena y vuelve: una sola linea
    item.title = dynamic ? tx("La canción se frena antes de volver")
                 : e.added ? tx("Tramo que marcaste")
                 : lasting ? tx("La canción cambia de tempo")
                 : slower ? tx("La canción se frena") : tx("La canción se acelera");
    const auto back = e.toEnd ? tx(" hasta el final") : tx(" hasta ") + clockText(e.to);
    if (e.mode == 0) {
        item.detail = tx("La dejamos a ") + bpmText(target) + " BPM, sin cambios.";
        if (e.stretch > 0.08)
            item.detail << " Se estira un " << juce::roundToInt(e.stretch * 100) << tx(" %: escúchalo.");
        item.primary = action("Respetar aquí", "Conservar el cambio de tempo en este sitio", ReviewAct::respect, e.id);
    } else {
        item.detail = e.mode == 2 ? tx("Se respeta, paso a paso") + back + "."
                                  : tx("Se respeta: ") + juce::String(e.bpm) + " BPM" + back + ".";
        item.primary = action("Enderezar aquí", "Llevar este sitio al tempo fijo", ReviewAct::straighten, e.id);
    }
    if (e.steps.size() >= 2 && e.mode != 2)
        item.more.push_back(action("Por pasos", "Conservarlo con un tempo entero en cada compás", ReviewAct::steps, e.id));
    item.more.push_back(action("Tempo…", "Escribir el tempo de este tramo", ReviewAct::typeTempo, e.id));
    item.more.push_back(action("No es un cambio", "Quitar este tramo de la lista", ReviewAct::notASection, e.id));
    addBoth(s, item);
    return item;
}

// Falso: no hace falta ninguna fila (ya esta resuelto y no toco el audio).
bool barItem(const Snapshot& s, const BarEntry& e, int size, ReviewItem& item) {
    using Issue = pipo::BarIssue::Kind;
    const auto issue = e.issue.kind;
    auto shown = e;
    shown.action = e.action != 0 ? e.action : e.recommended;
    shown.overlap = false;
    const int delta = barDelta(shown, size);
    const double seconds = 60.0 / std::max(40.0, s.beats ? s.beats->analysis.medianBpm : 120.0);
    item.from = e.issue.time;
    item.to = e.issue.time + std::max(1, e.issue.beats) * seconds;
    item.key = "compas " + juce::String(e.id, 3);
    const auto move = action("Mover…", "Llevar este arreglo a otro compás", ReviewAct::moveBar, e.id);
    const auto cut = action("Recortar", "Quitar los tiempos que sobran", ReviewAct::bar, e.id, 1);
    const auto extend = action("Repetir audio", "Repetir audio parecido para completar el compás", ReviewAct::bar, e.id, 2);
    const auto leave = action("Dejar igual", "No tocar este compás", ReviewAct::bar, e.id, 0);

    if (issue == Issue::slip) {
        if (e.action != 0 || e.chosen) return false; // ya esta corregido (o descartado) y no toca el audio
        item.kind = Kind::miscount;
        item.title = tx("Aquí los tiempos se contaron raro");
        item.detail = tx("Se puede recontar sin cortar audio.");
        item.primary = action("Recontar", "Corregir la cuenta, sin cortar audio", ReviewAct::bar, e.id, 1);
        item.more.push_back(leave);
        return true;
    }
    if (issue == Issue::unclear) {
        if (e.chosen) return false;
        item.kind = Kind::count;
        item.title = tx("Aquí el compás no está claro");
        item.detail = tx("Escúchalo. Si va mal, marca el 1 a mano.");
        item.primary = action("Marcar a mano", "Marcar el 1 a mano en este pasaje", ReviewAct::tap);
        item.more.push_back(leave);
        return true;
    }
    if (e.manual) {
        item.kind = Kind::change;
        item.title = (delta < 0 ? tx("Tu cambio: se recortó ") : tx("Tu cambio: se repitió ")) + beatsText(std::abs(delta));
        item.primary = action("Quitar", "Quitar este cambio", ReviewAct::bar, e.id, 0);
        item.more.push_back(move);
        return true;
    }
    if (e.action != 0) {
        item.kind = Kind::change;
        item.title = (delta < 0 ? tx("Compás arreglado: se recortó ") : tx("Compás arreglado: se repitió ")) + beatsText(std::abs(delta));
        if (e.overlap) item.title = tx("Se pisa con otro arreglo: no se aplica");
        item.primary = action("Quitar arreglo", "Dejar el compás como estaba", ReviewAct::bar, e.id, 0);
        item.more.push_back(e.action == 1 ? extend : cut);
        item.more.push_back(move);
        return true;
    }
    if (e.chosen || e.recommended == 0) return false;
    item.kind = Kind::proposal;
    item.title = tx(delta < 0 ? (delta == -1 ? "Aquí parece que sobra " : "Aquí parece que sobran ")
                              : (delta == 1 ? "Aquí parece que falta " : "Aquí parece que faltan ")) +
                 beatsText(std::abs(delta));
    item.detail = e.recommended == 1 ? tx("Proponemos recortarlo. No se corta nada sin tu permiso.")
                                     : tx("Proponemos repetir un trozo parecido, solo si aceptas.");
    item.primary = e.recommended == 1 ? action("Recortar", "Aceptar: quitar los tiempos que sobran", ReviewAct::bar, e.id, 1)
                                      : action("Repetir audio", "Aceptar: completar el compás con audio parecido", ReviewAct::bar,
                                               e.id, 2);
    item.more.push_back(e.recommended == 1 ? extend : cut);
    item.more.push_back(leave);
    item.more.push_back(move);
    return true;
}

bool samePlace(const ReviewItem& a, const ReviewItem& b) { return a.from < b.to + 2.0 && b.from < a.to + 2.0; }

} // namespace

std::vector<ReviewItem> reviewItems(const Snapshot& s, bool weak) {
    std::vector<ReviewItem> all;
    if (!s.analysis || !s.beats) return all;
    const double target = chosenBpm(s);
    const int size = std::max(1, s.grid.beatsPerBar);
    for (const auto& e : s.sections)
        if (!e.metre) all.push_back(sectionItem(s, e, target));
    for (const auto& e : s.bars) {
        ReviewItem item;
        const bool row = barItem(s, e, size, item);
        // Un compas distinto y su arreglo son lo mismo: una sola fila.
        const SectionEntry* metre = nullptr;
        for (const auto& m : s.sections)
            if (m.metre && std::abs(m.id - e.id) < 0.5) metre = &m;
        if (metre != nullptr && metre->mode != 0) {
            ReviewItem kept;
            kept.kind = Kind::metre;
            kept.from = metre->from;
            kept.to = metre->to;
            kept.key = item.key.isNotEmpty() ? item.key : "compas " + juce::String(e.id, 3);
            const auto name = juce::String(metre->beats) + (s.metre.quartersPerBeat < 0.75 ? "/8" : "/4");
            kept.title = tx("Hay un compás de ") + name;
            kept.detail = tx("Se respeta tal como está.");
            kept.primary = action("Arreglar compás", "Completarlo o recortarlo en vez de respetarlo", ReviewAct::straighten,
                                  metre->id);
            all.push_back(std::move(kept));
            continue;
        }
        if (!row) continue;
        // Cortar o repetir audio solo se propone solo cuando las pruebas son claras.
        using Issue = pipo::BarIssue::Kind;
        if (!weak && !e.chosen && e.action == 0 && (e.issue.kind == Issue::shortBar || e.issue.kind == Issue::longBar) &&
            e.issue.confidence < pipo::kAutoBarConfidence)
            continue;
        if (metre != nullptr)
            item.more.push_back(action("Respetar el compás", "Dejar ese compás como es, sin cortar ni repetir", ReviewAct::respect,
                                       metre->id));
        addBoth(s, item);
        all.push_back(std::move(item));
    }
    for (const auto& d : visibleDoubts(s)) all.push_back(doubtItem(d));

    std::stable_sort(all.begin(), all.end(), [](const ReviewItem& a, const ReviewItem& b) {
        return a.kind != b.kind ? a.kind < b.kind : a.from < b.from;
    });
    // Lo que cae en el mismo sitio va en una sola fila: la mas importante.
    std::vector<ReviewItem> merged;
    for (auto& item : all) {
        ReviewItem* host = nullptr;
        for (auto& kept : merged)
            if (samePlace(kept, item) && kept.kind != item.kind) {
                host = &kept;
                break;
            }
        if (host == nullptr) {
            merged.push_back(std::move(item));
        } else if (item.kind == Kind::tempo || item.kind == Kind::proposal) {
            host->more.push_back(item.primary); // sus acciones siguen a mano
            host->more.insert(host->more.end(), item.more.begin(), item.more.end());
        }
    }
    // Las dudas de poco peso, juntas.
    std::vector<ReviewItem> faint;
    for (const auto& item : merged)
        if (item.kind == Kind::weak) faint.push_back(item);
    if (faint.size() > 1) {
        merged.erase(std::remove_if(merged.begin(), merged.end(), [](const ReviewItem& i) { return i.kind == Kind::weak; }),
                     merged.end());
        ReviewItem group;
        group.kind = Kind::weak;
        group.key = "debiles";
        group.from = faint.front().from;
        group.to = faint.front().to;
        group.title = juce::String(static_cast<int>(faint.size())) + tx(" partes con pulso débil");
        group.detail = tx("Suelen estar bien. Escuchar pone la primera.");
        std::vector<std::pair<double, double>> ranges;
        for (const auto& w : faint) ranges.push_back({w.from, w.to});
        group.primary = okAction(ranges);
        for (const auto& w : faint) {
            auto a = action("", "Escuchar esta parte", ReviewAct::listen);
            a.text = tx("▶ ") + clockText(w.from);
            a.ranges = {{w.from, w.to}};
            group.more.push_back(a);
        }
        merged.push_back(std::move(group));
    }
    if (s.lost > 0) { // nunca deja de aplicarse algo sin decirlo
        ReviewItem item;
        item.kind = Kind::change;
        item.key = "perdidos";
        item.title = s.lost == 1 ? tx("Un ajuste tuyo ya no se puede aplicar")
                                 : juce::String(s.lost) + tx(" ajustes tuyos ya no se pueden aplicar");
        item.detail = tx("Cambiaron los tiempos donde estaba.");
        item.primary = action("Deshacer", "Deshacer el último cambio", ReviewAct::undo);
        merged.insert(merged.begin(), std::move(item));
    }
    return merged;
}

juce::String reviewSummary(const Snapshot& s, const std::vector<ReviewItem>& items) {
    if (!s.song) return tx(s.busy != JobKind::none ? "Cargando la canción…" : "Abre una canción para empezar.");
    if (!s.analysis || !s.beats) return tx(s.busy != JobKind::none ? "Escuchando la canción…" : "Falta analizar la canción.");
    juce::String text;
    if (s.result) text << "Listo: ";
    text << bpmText(chosenBpm(s)) << " BPM, " << pipo::metreName(s.metre.metre) << ". ";
    int decide = 0;
    for (const auto& i : items) decide += i.pending();
    if (decide > 0)
        text << "Hay " << decide << (decide == 1 ? " lugar para decidir." : " lugares para decidir.");
    else if (items.empty())
        text << tx("Todo en orden.");
    else
        text << tx("Nada obligatorio; si quieres, escucha lo de abajo.");
    return text;
}

std::pair<double, double> listenRange(const Snapshot& s, double from, double to) {
    const double length = s.song ? s.song->audio->duration() : to;
    double start = from - 4.0, end = std::max(from, to) + 4.0;
    const auto& lines = s.barLines;
    if (lines.size() > 1) {
        const auto barAt = [&](double time) {
            int j = 0;
            while (j + 1 < static_cast<int>(lines.size()) && lines[static_cast<std::size_t>(j + 1)].time <= time + 0.15) ++j;
            return j;
        };
        // Un tramo largo se escucha por su principio: no hace falta oirlo entero.
        const int first = barAt(from), last = juce::jlimit(first, first + 3, barAt(std::max(from, to - 0.3)));
        const auto at = [&](int j) {
            return lines[static_cast<std::size_t>(juce::jlimit(0, static_cast<int>(lines.size()) - 1, j))].time;
        };
        start = at(first - 2);
        end = at(last + 3);
    }
    start = juce::jlimit(0.0, length, start);
    return {start, juce::jlimit(start, length, end)};
}

} // namespace pipoapp
