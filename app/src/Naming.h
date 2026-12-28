// Nombres de notas y acordes, y digitaciones de guitarra. Portado de PipoEdit
// (macos/Sources/PipoUI/Harmony.swift), del mismo autor; ver THIRD_PARTY.md.
#pragma once
#include <juce_core/juce_core.h>

#include <array>
#include <vector>

#include "pipo/Harmony.h"

namespace pipoapp {

inline const std::vector<int>& chordIntervals(int quality) {
    static const std::vector<std::vector<int>> all{{0, 4, 7},     {0, 3, 7}, {0, 4, 7, 10}, {0, 4, 7, 11},
                                                   {0, 3, 7, 10}, {0, 3, 6}, {0, 5, 7},     {0, 2, 7}};
    return all[static_cast<std::size_t>(juce::jlimit(0, 7, quality))];
}

// Mayor o menor. Un sus no dice cual es, asi que se queda como mayor.
inline int simpleQuality(int q) { return q == 1 || q == 4 || q == 5 ? 1 : 0; }

inline std::vector<pipo::Chord> simplified(const std::vector<pipo::Chord>& chords) {
    std::vector<pipo::Chord> out;
    for (auto c : chords) {
        c.quality = simpleQuality(c.quality);
        if (!out.empty() && out.back().root == c.root && out.back().quality == c.quality) out.back().end = c.end;
        else out.push_back(c);
    }
    return out;
}

struct Naming {
    bool latin = true, flats = false;
    Naming(bool useLatin, int key, bool minor) : latin(useLatin) {
        const int major = key < 0 ? 0 : minor ? (key + 3) % 12 : key;
        flats = major == 5 || major == 10 || major == 3 || major == 8 || major == 1; // se escriben con bemoles
    }
    juce::String note(int n) const {
        static const char* const latinSharp[] = {"Do", "Do♯", "Re", "Re♯", "Mi", "Fa", "Fa♯", "Sol", "Sol♯", "La", "La♯", "Si"};
        static const char* const latinFlat[] = {"Do", "Re♭", "Re", "Mi♭", "Mi", "Fa", "Sol♭", "Sol", "La♭", "La", "Si♭", "Si"};
        static const char* const sharp[] = {"C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"};
        static const char* const flat[] = {"C", "D♭", "D", "E♭", "E", "F", "G♭", "G", "A♭", "A", "B♭", "B"};
        const auto i = ((n % 12) + 12) % 12;
        return juce::String::fromUTF8((latin ? (flats ? latinFlat : latinSharp) : (flats ? flat : sharp))[i]);
    }
    juce::String chord(const pipo::Chord& c, int shift = 0) const {
        static const char* const suffix[] = {"", "m", "7", "maj7", "m7", "dim", "sus4", "sus2"};
        return c.root < 0 ? juce::String::fromUTF8("–") : note(c.root + shift) + suffix[juce::jlimit(0, 7, c.quality)];
    }
    juce::String key(int k, bool minor) const { return note(k) + (minor ? " menor" : " mayor"); }
};

// De la cuerda 6 a la 1; -1 = no se toca.
struct GuitarShape {
    static constexpr std::array<int, 6> kTuning{40, 45, 50, 55, 59, 64};
    std::array<int, 6> frets{}, fingers{}; // dedo 0: ninguno

    GuitarShape(int root, int quality) {
        struct Open {
            int root, quality;
            std::array<int, 6> frets, fingers;
        };
        static constexpr Open open[] = {
            {4, 0, {0, 2, 2, 1, 0, 0}, {0, 2, 3, 1, 0, 0}},  {9, 0, {-1, 0, 2, 2, 2, 0}, {0, 0, 1, 2, 3, 0}},
            {2, 0, {-1, -1, 0, 2, 3, 2}, {0, 0, 0, 1, 3, 2}}, {7, 0, {3, 2, 0, 0, 0, 3}, {2, 1, 0, 0, 0, 3}},
            {0, 0, {-1, 3, 2, 0, 1, 0}, {0, 3, 2, 0, 1, 0}},  {4, 1, {0, 2, 2, 0, 0, 0}, {0, 1, 2, 0, 0, 0}},
            {9, 1, {-1, 0, 2, 2, 1, 0}, {0, 0, 2, 3, 1, 0}},  {2, 1, {-1, -1, 0, 2, 3, 1}, {0, 0, 0, 2, 3, 1}}};
        for (const auto& o : open)
            if (o.root == root && o.quality == quality) {
                frets = o.frets;
                fingers = o.fingers;
                return;
            }
        struct Shape {
            bool has;
            std::array<int, 6> frets, fingers;
        };
        // Cejillas con forma de Mi y de La, por calidad.
        static constexpr Shape e[8] = {{true, {0, 2, 2, 1, 0, 0}, {1, 3, 4, 2, 1, 1}}, {true, {0, 2, 2, 0, 0, 0}, {1, 3, 4, 1, 1, 1}},
                                       {true, {0, 2, 0, 1, 0, 0}, {1, 3, 1, 2, 1, 1}}, {true, {0, 2, 1, 1, 0, 0}, {1, 4, 2, 3, 1, 1}},
                                       {true, {0, 2, 0, 0, 0, 0}, {1, 3, 1, 1, 1, 1}}, {false, {}, {}},
                                       {true, {0, 2, 2, 2, 0, 0}, {1, 2, 3, 4, 1, 1}}, {false, {}, {}}};
        static constexpr Shape a[8] = {{true, {-1, 0, 2, 2, 2, 0}, {0, 1, 3, 3, 3, 1}}, {true, {-1, 0, 2, 2, 1, 0}, {0, 1, 3, 4, 2, 1}},
                                       {true, {-1, 0, 2, 0, 2, 0}, {0, 1, 3, 1, 4, 1}}, {true, {-1, 0, 2, 1, 2, 0}, {0, 1, 3, 2, 4, 1}},
                                       {true, {-1, 0, 2, 0, 1, 0}, {0, 1, 3, 1, 2, 1}}, {true, {-1, 0, 1, 2, 1, -1}, {0, 1, 2, 4, 3, 0}},
                                       {true, {-1, 0, 2, 2, 3, 0}, {0, 1, 3, 3, 4, 1}}, {true, {-1, 0, 2, 2, 0, 0}, {0, 1, 3, 4, 1, 1}}};
        const int q = juce::jlimit(0, 7, quality), ef = (root - 4 + 12) % 12, af = (root - 9 + 12) % 12;
        const bool useE = e[q].has && (!a[q].has || ef <= af);
        const auto& shape = useE ? e[q] : a[q];
        const int shift = useE ? ef : af;
        for (std::size_t i = 0; i < 6; ++i) {
            frets[i] = shape.frets[i] < 0 ? -1 : shape.frets[i] + shift;
            fingers[i] = shift == 0 || frets[i] < 0 ? 0 : shape.fingers[i];
        }
    }
};

} // namespace pipoapp
