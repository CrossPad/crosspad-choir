// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the choir knows: the five vowels (formant tables for a low and a high
// singer), the six choirs SIZE walks through, the scales and their chords.
#pragma once

#include <cstdint>

namespace choir {

constexpr int kFormants = 5;
constexpr int kVowels = 5;             // u o a e i, the way the mouth opens
constexpr int kParts = 4;              // bass, tenor, alto, soprano: the chord row
constexpr int kGroups = 16;            // 0..3 = the parts, 4..15 = the solo note of that pad

/// A vowel's formants: centre Hz, bandwidth Hz, level dB of the spectral
/// envelope at the lips (source slope included), F1 = 0 dB.
struct Vowel {
    float hz[kFormants];
    float bw[kFormants];
    float db[kFormants];
};

constexpr const char* kVowelName[kVowels] = {"U", "O", "A", "E", "I"};

// clang-format off
constexpr Vowel kLow[kVowels] = {
    {{325,  700, 2300, 3000, 3400}, {55,  80, 110, 140, 170}, {0, -13, -33, -34, -40}},
    {{430,  820, 2450, 2900, 3350}, {60,  80, 110, 130, 160}, {0, -10, -27, -26, -34}},
    {{680, 1120, 2500, 2950, 3400}, {75,  90, 120, 130, 160}, {0,  -5, -20, -19, -27}},
    {{440, 1800, 2500, 3000, 3450}, {60,  90, 120, 130, 160}, {0, -14, -17, -19, -27}},
    {{290, 2050, 2750, 3200, 3600}, {50, 100, 130, 140, 170}, {0, -20, -21, -23, -31}},
};
constexpr Vowel kHigh[kVowels] = {
    {{360,  760, 2650, 3400, 4100}, {70,  95, 130, 170, 200}, {0, -14, -36, -38, -46}},
    {{480,  900, 2700, 3400, 4100}, {75,  95, 130, 160, 200}, {0, -10, -30, -31, -40}},
    {{820, 1280, 2800, 3450, 4150}, {90, 110, 140, 160, 200}, {0,  -5, -22, -23, -33}},
    {{480, 2150, 2850, 3500, 4200}, {75, 110, 140, 160, 200}, {0, -14, -18, -22, -32}},
    {{330, 2550, 3200, 3800, 4400}, {65, 120, 150, 170, 200}, {0, -20, -22, -26, -36}},
};
// clang-format on

/// One detent of SIZE.
struct Size {
    const char* name;
    uint8_t singers;                   ///< a note
    float tract;                       ///< formant frequencies times this: a short throat is above 1
    float type;                        ///< 0 = the low table, 1 = the high one, below 0 = by the note
    int8_t shift;                      ///< the solo notes, semitones
    int8_t below;                      ///< the third singer of a solo note, semitones
    uint8_t bassLo, bassHi, upLo, upHi;   ///< where the chord's voices live, MIDI notes
    float vibCents;
    float vibHz;
};
constexpr int kSizes = 6;
constexpr Size kSizeDefs[kSizes] = {
    {"ONE CHILD", 1, 1.17f, 1.0f, 0, 0, 55, 69, 62, 81, 12.0f, 5.9f},
    {"CHILDREN", 3, 1.14f, 1.0f, 0, 0, 55, 69, 62, 81, 13.0f, 5.8f},
    {"WOMEN", 3, 1.0f, 1.0f, 0, 0, 52, 66, 59, 78, 32.0f, 5.6f},
    {"MIXED", 3, 1.0f, -1.0f, 0, -12, 40, 55, 53, 74, 30.0f, 5.4f},
    {"MEN", 3, 1.0f, 0.0f, -12, 0, 38, 52, 48, 67, 28.0f, 5.1f},
    {"DEEP", 3, 0.9f, 0.0f, -12, -12, 36, 48, 44, 62, 20.0f, 4.7f},
};

struct Scale {
    const char* name;
    uint8_t step[7];
    uint8_t chord[4];                  ///< the scale degrees the bottom row's chords stand on
};
constexpr int kScales = 5;
constexpr Scale kScaleDefs[kScales] = {
    {"MAJOR", {0, 2, 4, 5, 7, 9, 11}, {0, 5, 3, 4}},
    {"MINOR", {0, 2, 3, 5, 7, 8, 10}, {0, 5, 3, 6}},
    {"DORIAN", {0, 2, 3, 5, 7, 9, 10}, {0, 3, 6, 4}},
    {"LYDIAN", {0, 2, 4, 6, 7, 9, 11}, {0, 1, 5, 4}},
    {"HARMONIC", {0, 2, 3, 5, 7, 8, 11}, {0, 3, 5, 4}},
};
constexpr const char* kKeyName[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};

} // namespace choir
