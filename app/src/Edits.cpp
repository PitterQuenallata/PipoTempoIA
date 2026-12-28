#include "Edits.h"

#include <algorithm>
#include <cmath>

#include "pipo/Bars.h"

namespace pipoapp {
namespace {

constexpr double kMatch = 0.06;  // tolerancia para reconocer un marcador automatico
constexpr double kMinGap = 0.05; // separacion minima entre marcadores

std::size_t sampleOf(double seconds, double rate, std::size_t frames) {
    return static_cast<std::size_t>(juce::jlimit<juce::int64>(0, static_cast<juce::int64>(frames), std::llround(seconds * rate)));
}

} // namespace

int EditedBeats::indexNear(double time) const {
    const auto& times = analysis.map.beatTimes();
    if (times.empty()) return -1;
    auto it = std::lower_bound(times.begin(), times.end(), time);
    if (it == times.end()) return static_cast<int>(times.size()) - 1;
    if (it != times.begin() && time - *(it - 1) < *it - time) --it;
    return static_cast<int>(it - times.begin());
}

EditedBeats applyBeatEdits(const pipo::Analysis& detected, const BeatEdits& edits) {
    EditedBeats out;
    out.analysis = detected;
    const auto& shown = detected.map.beatTimes();
    if (edits.anchors.empty() && edits.removed.empty()) {
        out.key = shown;
        out.anchor.assign(shown.size(), -1);
        return out;
    }

    struct Item {
        pipo::Beat beat;
        double key;
        int anchor;
    };
    const auto& beats = detected.tracking.beats;
    const bool hasDownbeats = !beats.empty() && beats.front().downbeat >= 0;
    std::vector<bool> removed(beats.size(), false);
    const auto nearest = [&](double time) {
        int best = -1;
        for (std::size_t i = 0; i < shown.size(); ++i)
            if (std::abs(shown[i] - time) <= kMatch && (best < 0 || std::abs(shown[i] - time) < std::abs(shown[static_cast<std::size_t>(best)] - time)))
                best = static_cast<int>(i);
        return best;
    };
    for (double time : edits.removed)
        if (const int i = nearest(time); i >= 0) removed[static_cast<std::size_t>(i)] = true;

    std::vector<Item> items;
    for (std::size_t i = 0; i < beats.size(); ++i) {
        if (removed[i]) continue;
        bool covered = false; // un marcador fijo ocupa su sitio
        for (const auto& a : edits.anchors) covered = covered || std::abs(a.time - shown[i]) < kMinGap;
        if (!covered) items.push_back({beats[i], shown[i], -1});
    }
    for (std::size_t k = 0; k < edits.anchors.size(); ++k) {
        const auto& a = edits.anchors[k];
        pipo::Beat beat;
        beat.time = a.time;
        beat.weight = beat.evidence = 1;
        const int origin = a.origin >= 0 ? nearest(a.origin) : -1;
        beat.downbeat = !hasDownbeats ? -1 : origin >= 0 ? beats[static_cast<std::size_t>(origin)].downbeat : 0;
        beat.agree = 1;
        items.push_back({beat, -1, static_cast<int>(k)});
    }
    std::sort(items.begin(), items.end(), [](const Item& x, const Item& y) { return x.beat.time < y.beat.time; });

    auto& a = out.analysis;
    a.tracking.beats.clear();
    for (const auto& it : items) a.tracking.beats.push_back(it.beat);
    const auto fitted = pipo::TempoMap::fit(a.tracking.beats, 0.5).beatTimes();
    auto times = fitted;
    const int n = static_cast<int>(times.size());

    // Correccion que lleva cada marcador fijo a su sitio y se desvanece en unos beats.
    constexpr int reach = 4;
    std::vector<std::pair<int, double>> fixed; // (indice, correccion)
    for (int i = 0; i < n; ++i)
        if (items[static_cast<std::size_t>(i)].anchor >= 0)
            fixed.push_back({i, items[static_cast<std::size_t>(i)].beat.time - fitted[static_cast<std::size_t>(i)]});
    for (std::size_t f = 0; f < fixed.size(); ++f) {
        const auto [k, d] = fixed[f];
        const int left = f > 0 ? fixed[f - 1].first : k - reach;
        const int right = f + 1 < fixed.size() ? fixed[f + 1].first : k + reach;
        for (int i = std::max({0, k - reach + 1, left + 1}); i <= std::min({n - 1, k + reach - 1, right - 1}); ++i) {
            const double own = i < k ? static_cast<double>(i - std::max(left, k - reach)) / (k - std::max(left, k - reach))
                                     : static_cast<double>(std::min(right, k + reach) - i) / (std::min(right, k + reach) - k);
            times[static_cast<std::size_t>(i)] += d * own;
        }
        times[static_cast<std::size_t>(k)] = items[static_cast<std::size_t>(k)].beat.time;
    }
    // Monotonia: los fijos no se mueven; los automaticos se apartan.
    int previous = -1;
    for (std::size_t f = 0; f <= fixed.size(); ++f) {
        const int next = f < fixed.size() ? fixed[f].first : n;
        const double low = previous >= 0 ? times[static_cast<std::size_t>(previous)] : -1e9;
        const double high = next < n ? times[static_cast<std::size_t>(next)] : 1e9;
        const int count = next - previous - 1;
        const double gap = std::min(kMinGap, std::max(1e-4, (high - low) / (count + 2)));
        double last = low;
        for (int i = previous + 1; i < next; ++i) {
            auto& t = times[static_cast<std::size_t>(i)];
            const double ceiling = high - gap * (next - i);
            t = std::min(std::max(t, last + gap), std::max(ceiling, last + 1e-4));
            last = t;
        }
        previous = next;
    }
    a.map = pipo::TempoMap::fromBeatTimes(times);

    for (const auto& it : items) {
        out.key.push_back(it.key);
        out.anchor.push_back(it.anchor);
    }

    bool found = false;
    for (std::size_t i = 0; i < a.tracking.beats.size(); ++i) {
        if (a.tracking.beats[i].weight <= 0) continue;
        if (!found) a.firstBeat = static_cast<double>(i);
        found = true;
        a.lastBeat = static_cast<double>(i);
    }
    const auto span = static_cast<std::size_t>(std::min(4.0, a.lastBeat - a.firstBeat));
    std::vector<double> bpms;
    for (auto i = static_cast<std::size_t>(a.firstBeat); span > 0 && i + span <= static_cast<std::size_t>(a.lastBeat); ++i)
        bpms.push_back(60.0 * static_cast<double>(span) / (times[i + span] - times[i]));
    if (!bpms.empty()) {
        std::sort(bpms.begin(), bpms.end());
        a.minBpm = bpms.front();
        a.maxBpm = bpms.back();
        a.medianBpm = bpms[bpms.size() / 2];
    }
    if (hasDownbeats) {
        std::vector<double> q;
        for (const auto& b : a.tracking.beats) q.push_back(b.downbeat);
        const auto bars = pipo::estimateBars(q);
        a.beatsPerBar = bars.beatsPerBar;
        a.barPhase = bars.phase;
        a.barConfidence = bars.confidence;
    }
    return out;
}

double Timeline::toEdited(double base) const noexcept {
    if (segments.empty()) return base;
    for (const auto& s : segments)
        if (base >= s.base && base < s.base + s.length) return s.edited + (base - s.base);
    for (const auto& s : segments) {
        if (base < s.base) return &s == segments.data() ? s.edited + (base - s.base) : s.edited;
        if (base < s.base + s.length) return s.edited + (base - s.base);
    }
    const auto& s = segments.back();
    return s.edited + (base - s.base);
}

double Timeline::toBase(double edited) const noexcept {
    if (segments.empty()) return edited;
    const Segment* at = &segments.front();
    for (const auto& s : segments)
        if (s.edited <= edited) at = &s;
    return at->base + (edited - at->edited);
}

std::vector<std::pair<double, double>> Timeline::ranges(double from, double to) const {
    if (segments.empty()) return {{from, to}};
    std::vector<std::pair<double, double>> out;
    for (const auto& s : segments) {
        const double a = std::max(from, s.base), b = std::min(to, s.base + s.length);
        if (b > a + 1e-6) out.push_back({s.edited + (a - s.base), s.edited + (b - s.base)});
    }
    return out;
}

namespace {
// Aplica un recorte al mapa: desaparecen sus pulsos.
void eraseFrom(pipo::TimeGrid& grid, const ClipOp& op) {
    if (op.type == ClipOp::Type::remove) {
        grid.erase(op.from, op.to);
    } else if (op.type == ClipOp::Type::trim) {
        grid.erase(op.to, 1.0e9);
        grid.erase(0, op.from);
    }
}
} // namespace

Timeline Timeline::build(const std::vector<ClipOp>& ops, const pipo::TimeGrid& grid, double duration,
                         const std::vector<pipo::Piece>& pieces, pipo::TimeGrid* edited) {
    std::vector<Segment> segments;
    double length = 0;
    for (const auto& p : pieces) {
        const double seconds = grid.span(p.from, p.length);
        segments.push_back({length, grid.seconds(p.from), seconds});
        length += seconds;
    }
    const bool rearranged = !pieces.empty();
    if (!rearranged) segments = {{0, 0, duration}}, length = duration;
    const auto keep = [&](double from, double to) { // quita [from, to) del tiempo editado
        from = juce::jlimit(0.0, length, from);
        to = juce::jlimit(from, length, to);
        std::vector<Segment> next;
        for (const auto& s : segments) {
            const double end = s.edited + s.length;
            if (s.edited < from) next.push_back({s.edited, s.base, std::min(end, from) - s.edited});
            if (end > to) {
                const double start = std::max(s.edited, to);
                next.push_back({start - (to - from), s.base + (start - s.edited), end - start});
            }
        }
        segments = std::move(next);
        length -= to - from;
    };
    bool cut = false;
    auto current = pieces.empty() ? grid : pipo::piecesGrid(grid, pieces);
    for (const auto& op : ops) {
        const double from = current.seconds(op.from), to = current.seconds(op.to);
        if (op.type == ClipOp::Type::remove) {
            keep(from, to);
            cut = true;
        } else if (op.type == ClipOp::Type::trim) {
            keep(to, length);
            keep(0, from);
            cut = true;
        }
        eraseFrom(current, op);
    }
    if (edited) *edited = std::move(current);
    Timeline t;
    if (cut || rearranged) t.segments = std::move(segments);
    return t;
}

pipo::AudioBuffer applyClips(const pipo::AudioBuffer& audio, const pipo::TimeGrid& grid, const std::vector<ClipOp>& ops) {
    auto out = audio;
    const double sr = audio.sampleRate;
    auto current = grid;
    const auto at = [&](double beat) { return sampleOf(current.seconds(beat), sr, out.frames()); };
    const auto shortFade = static_cast<std::size_t>(0.005 * sr), cutFade = static_cast<std::size_t>(0.008 * sr);
    // Ganancia `g` en [from, to). Las rampas acaban justo en cada limite, para no tocar el ataque
    // que cae en la linea de rejilla: la de entrada antes de `from`, la de vuelta dentro del tramo.
    const auto level = [&](std::size_t from, std::size_t to, float g) {
        for (auto& c : out.channels) {
            const auto before = std::min(shortFade, from);
            const auto after = to < c.size() ? std::min(shortFade, to - from) : 0;
            for (std::size_t i = from; i < to - after; ++i) c[i] *= g;
            for (std::size_t i = 0; i < before; ++i)
                c[from - before + i] *= 1.0f + (g - 1.0f) * static_cast<float>(i + 1) / static_cast<float>(before + 1);
            for (std::size_t i = 0; i < after; ++i)
                c[to - after + i] *= g + (1.0f - g) * static_cast<float>(i + 1) / static_cast<float>(after);
        }
    };
    const auto remove = [&](std::size_t from, std::size_t to) {
        if (to <= from) return;
        for (auto& c : out.channels) {
            // El fundido acaba justo en el corte: lo que sigue empieza intacto, con su ataque.
            // Si se corta el final, basta con desvanecer.
            const bool tail = to >= c.size();
            const auto f = std::min({cutFade, from, to});
            for (std::size_t i = 0; i < f; ++i) {
                const float w = static_cast<float>(i + 1) / static_cast<float>(f + 1);
                c[from - f + i] = c[from - f + i] * (1.0f - w) + (tail ? 0.0f : c[to - f + i] * w);
            }
            c.erase(c.begin() + static_cast<std::ptrdiff_t>(from), c.begin() + static_cast<std::ptrdiff_t>(to));
        }
    };
    for (const auto& op : ops) {
        const auto from = at(std::min(op.from, op.to)), to = at(std::max(op.from, op.to));
        if (to <= from) continue;
        switch (op.type) {
            case ClipOp::Type::remove: remove(from, to); break;
            case ClipOp::Type::trim: {
                remove(to, out.frames());
                if (from > 0)
                    for (auto& c : out.channels) {
                        c.erase(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(std::min(from, c.size())));
                        for (std::size_t i = 0, n = std::min(shortFade / 2, c.size()); i < n; ++i)
                            c[i] *= static_cast<float>(i) / static_cast<float>(n);
                    }
                break;
            }
            case ClipOp::Type::silence: level(from, to, 0.0f); break;
            case ClipOp::Type::gain:
                level(from, to, static_cast<float>(std::pow(10.0, juce::jlimit(-48.0, 24.0, op.gainDb) / 20.0)));
                break;
            case ClipOp::Type::fadeIn:
            case ClipOp::Type::fadeOut: {
                const bool in = op.type == ClipOp::Type::fadeIn;
                for (auto& c : out.channels) {
                    // Fundido de salida: llega a cero un poco antes del final y vuelve en una rampa corta.
                    const auto back = !in && to < c.size() ? std::min(shortFade, to - from) : 0;
                    const auto end = to - back;
                    for (std::size_t i = from; i < end; ++i) {
                        const float x = static_cast<float>(i - from) / static_cast<float>(end - from);
                        c[i] *= in ? x : 1.0f - x;
                    }
                    for (std::size_t i = 0; i < back; ++i) c[end + i] *= static_cast<float>(i + 1) / static_cast<float>(back);
                    if (in) // rampa corta antes del silencio inicial
                        for (std::size_t i = 0, n = std::min(shortFade, from); i < n; ++i)
                            c[from - n + i] *= 1.0f - static_cast<float>(i + 1) / static_cast<float>(n);
                }
                break;
            }
        }
        eraseFrom(current, op);
    }
    return out;
}

void spliceAnchors(pipo::AudioBuffer& output, const pipo::AudioBuffer& source, const EditedBeats& beats,
                   const pipo::WarpPlan& plan) {
    const double sr = source.sampleRate, period = 60.0 / plan.targetBpm;
    const auto& times = beats.analysis.map.beatTimes();
    const auto frames = static_cast<juce::int64>(output.frames()), input = static_cast<juce::int64>(source.frames());
    const auto fade = static_cast<juce::int64>(0.008 * sr), before = static_cast<juce::int64>(0.012 * sr);
    const auto after = static_cast<juce::int64>(std::min(0.04, 0.4 * period) * sr);
    for (std::size_t k = 0; k < times.size(); ++k) {
        if (beats.anchor[k] < 0 && !(k < beats.placed.size() && beats.placed[k])) continue;
        const auto from = std::llround(times[k] * sr);
        const double beat = static_cast<double>(k) - plan.firstBeat + plan.leadBeats;
        const auto to = std::llround(plan.grid.empty() || plan.grid.singleTempo() ? beat * period * sr : plan.grid.seconds(beat) * sr);
        for (juce::int64 j = -before - fade; j < after + fade; ++j) {
            const auto o = to + j, i = from + j;
            if (o < 0 || o >= frames) continue;
            const float w = j < -before ? static_cast<float>(j + before + fade) / static_cast<float>(fade)
                            : j >= after ? static_cast<float>(after + fade - j) / static_cast<float>(fade)
                                         : 1.0f;
            for (std::size_t c = 0; c < output.channels.size(); ++c) {
                const float x = i >= 0 && i < input ? source.channels[c][static_cast<std::size_t>(i)] : 0.0f;
                auto& y = output.channels[c][static_cast<std::size_t>(o)];
                y = y * (1.0f - w) + x * w;
            }
        }
    }
}

namespace {
const char* const kTypes[] = {"trim", "remove", "silence", "gain", "fadeIn", "fadeOut"};
const char* const kBarTypes[] = {"move", "shift", "count", "passage"};
}

void editsToXml(juce::XmlElement& parent, const BeatEdits& beats, const std::vector<ClipOp>& clips) {
    if (beats.one >= 0) parent.setAttribute("one", beats.one);
    for (const auto& a : beats.anchors) {
        auto* e = parent.createNewChildElement("anchor");
        e->setAttribute("t", a.time);
        e->setAttribute("from", a.origin);
    }
    for (double t : beats.removed) parent.createNewChildElement("removed")->setAttribute("t", t);
    for (const auto& b : beats.bars) {
        auto* e = parent.createNewChildElement("baredit");
        e->setAttribute("type", kBarTypes[static_cast<int>(b.type)]);
        e->setAttribute("at", b.at);
        e->setAttribute("to", b.to);
        e->setAttribute("n", b.amount);
        e->setAttribute("onward", b.onward);
        for (double t : b.lines) e->createNewChildElement("l")->setAttribute("t", t);
    }
    for (const auto& f : beats.flex) {
        auto* e = parent.createNewChildElement("flex");
        e->setAttribute("at", f.at);
        e->setAttribute("line", f.line);
        e->setAttribute("unit", f.unit);
        e->setAttribute("snapped", f.snapped);
    }
    for (const auto& op : clips) {
        auto* e = parent.createNewChildElement("clip");
        e->setAttribute("type", kTypes[static_cast<int>(op.type)]);
        e->setAttribute("from", op.from);
        e->setAttribute("to", op.to);
        e->setAttribute("db", op.gainDb);
    }
}

void editsFromXml(const juce::XmlElement& parent, BeatEdits& beats, std::vector<ClipOp>& clips) {
    const auto valid = [](double v) { return std::isfinite(v) && std::abs(v) < 1.0e7; };
    beats = {};
    clips.clear();
    const double one = parent.getDoubleAttribute("one", -1);
    beats.one = valid(one) ? one : -1;
    for (const auto* e : parent.getChildIterator()) {
        if (e->hasTagName("anchor") && valid(e->getDoubleAttribute("t")))
            beats.anchors.push_back({e->getDoubleAttribute("t"), e->getDoubleAttribute("from", -1)});
        else if (e->hasTagName("removed") && valid(e->getDoubleAttribute("t")))
            beats.removed.push_back(e->getDoubleAttribute("t"));
        else if (e->hasTagName("baredit")) {
            BarEdit b;
            int type = -1;
            for (int i = 0; i < 4; ++i)
                if (e->getStringAttribute("type") == kBarTypes[i]) type = i;
            b.type = static_cast<BarEdit::Type>(type);
            b.at = e->getDoubleAttribute("at", -1);
            b.to = e->getDoubleAttribute("to", -1);
            b.amount = juce::jlimit(-32, 32, e->getIntAttribute("n"));
            b.onward = e->getBoolAttribute("onward");
            for (const auto* l : e->getChildWithTagNameIterator("l"))
                if (valid(l->getDoubleAttribute("t"))) b.lines.push_back(l->getDoubleAttribute("t"));
            if (type >= 0 && valid(b.at) && valid(b.to)) beats.bars.push_back(b);
        }
        else if (e->hasTagName("flex")) {
            FlexPin f{e->getDoubleAttribute("at", -1), e->getDoubleAttribute("line", -1), e->getDoubleAttribute("unit", 1),
                      e->getBoolAttribute("snapped", true)};
            if (valid(f.at) && valid(f.line) && valid(f.unit) && f.at >= 0 && f.unit > 0 && f.unit <= 32) beats.flex.push_back(f);
        }
        else if (e->hasTagName("clip")) {
            ClipOp op;
            int type = -1;
            for (int i = 0; i < 6; ++i)
                if (e->getStringAttribute("type") == kTypes[i]) type = i;
            op.type = static_cast<ClipOp::Type>(type);
            op.from = e->getDoubleAttribute("from");
            op.to = e->getDoubleAttribute("to");
            op.gainDb = e->getDoubleAttribute("db");
            if (type >= 0 && valid(op.from) && valid(op.to) && valid(op.gainDb) && op.to > op.from) clips.push_back(op);
        }
    }
    std::sort(beats.anchors.begin(), beats.anchors.end(), [](const Anchor& a, const Anchor& b) { return a.time < b.time; });
}

juce::String editsToString(const BeatEdits& beats, const std::vector<ClipOp>& clips) {
    juce::XmlElement xml("e");
    editsToXml(xml, beats, clips);
    return xml.toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
}

} // namespace pipoapp
