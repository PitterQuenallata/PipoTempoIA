#include "pipo/TimeGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pipo {
namespace {
constexpr double kTiny = 1e-9;
}

TimeGrid TimeGrid::constant(double bpm, int beatsPerBar) {
    TimeGrid g;
    g.append({0, bpm, beatsPerBar});
    return g;
}

void TimeGrid::append(GridSegment segment) {
    auto all = segments();
    all.push_back(segment);
    rebuild(std::move(all));
}

std::vector<GridSegment> TimeGrid::segments() const {
    std::vector<GridSegment> out;
    for (const auto& p : parts_) out.push_back(p.segment);
    return out;
}

void TimeGrid::rebuild(std::vector<GridSegment> all) {
    std::vector<GridSegment> merged;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& s = all[i];
        if (s.beats <= kTiny && i + 1 < all.size()) continue; // solo el ultimo puede medir cero
        if (!merged.empty() && merged.back().bpm == s.bpm && merged.back().beatsPerBar == s.beatsPerBar)
            merged.back().beats += s.beats;
        else
            merged.push_back(s);
    }
    parts_.clear();
    double start = 0, seconds = 0;
    for (const auto& s : merged) {
        Part p{s, start, seconds, 0, 1};
        if (!parts_.empty()) {
            const auto& before = parts_.back();
            if (before.segment.beatsPerBar == s.beatsPerBar) { // solo cambia el tempo: los compases siguen
                p.barOrigin = before.barOrigin;
                p.barNumber = before.barNumber;
            } else {
                const double bars = std::ceil((start - before.barOrigin) / before.segment.beatsPerBar - 1e-6);
                p.barOrigin = start;
                p.barNumber = before.barNumber + static_cast<long long>(bars);
            }
        }
        parts_.push_back(p);
        seconds += s.beats * 60.0 / s.bpm;
        start += s.beats;
    }
}

bool TimeGrid::singleTempo() const {
    for (const auto& p : parts_)
        if (p.segment.bpm != parts_.front().segment.bpm) return false;
    return true;
}

const TimeGrid::Part& TimeGrid::partAt(double beat) const {
    std::size_t i = 0;
    while (i + 1 < parts_.size() && parts_[i + 1].start <= beat + kTiny) ++i;
    return parts_[i];
}

double TimeGrid::seconds(double beat) const {
    if (singleTempo()) return beat * 60.0 / parts_.front().segment.bpm; // igual que siempre, bit a bit
    const auto& p = partAt(beat);
    return p.seconds + (beat - p.start) * 60.0 / p.segment.bpm;
}

double TimeGrid::beat(double time) const {
    if (singleTempo()) return time * parts_.front().segment.bpm / 60.0;
    std::size_t i = 0;
    while (i + 1 < parts_.size() && parts_[i + 1].seconds <= time + kTiny) ++i;
    const auto& p = parts_[i];
    return p.start + (time - p.seconds) * p.segment.bpm / 60.0;
}

double TimeGrid::span(double from, double length) const {
    if (singleTempo()) return length * 60.0 / parts_.front().segment.bpm;
    return seconds(from + length) - seconds(from);
}

double TimeGrid::bpmAt(double beat) const { return partAt(beat).segment.bpm; }

TimeGrid::Bar TimeGrid::barAt(double beat) const {
    const auto& p = partAt(beat);
    const int size = std::max(1, p.segment.beatsPerBar);
    const auto k = static_cast<long long>(std::floor((beat - p.barOrigin) / size + 1e-6));
    return {p.barNumber + k, p.barOrigin + static_cast<double>(k) * size, size};
}

double TimeGrid::barStart(long long number) const {
    std::size_t i = 0;
    while (i + 1 < parts_.size() && parts_[i + 1].barNumber <= number) ++i;
    const auto& p = parts_[i];
    return p.barOrigin + static_cast<double>(number - p.barNumber) * p.segment.beatsPerBar;
}

std::vector<GridSegment> TimeGrid::slice(double from, double length) const {
    std::vector<GridSegment> out;
    const double to = from + length;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        const double a = i == 0 ? -std::numeric_limits<double>::infinity() : parts_[i].start;
        const double b = i + 1 < parts_.size() ? parts_[i + 1].start : std::numeric_limits<double>::infinity();
        const double x = std::max(a, from), y = std::min(b, to);
        if (y - x > kTiny) out.push_back({y - x, parts_[i].segment.bpm, parts_[i].segment.beatsPerBar});
    }
    return out;
}

void TimeGrid::erase(double from, double to) {
    if (parts_.empty() || to <= from) return;
    auto kept = slice(0, from);
    const double end = std::max(to, parts_.back().start + parts_.back().segment.beats);
    const auto after = slice(to, end - to);
    kept.insert(kept.end(), after.begin(), after.end());
    if (kept.empty()) kept = {{0, parts_.back().segment.bpm, parts_.back().segment.beatsPerBar}};
    rebuild(std::move(kept));
}

} // namespace pipo
