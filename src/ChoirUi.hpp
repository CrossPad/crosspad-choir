// SPDX-License-Identifier: GPL-3.0-or-later
//
// The choir's screen, 320 x 240 whole: mouths on stems, one per voice. Four
// big ones in front are the choir (bass to soprano), twelve small ones behind
// are the solo pads. A stem grows with the pitch, the mouth takes the vowel's
// shape and colour, a closed one breathes. On top: the chord and the key, or
// the setting being turned.
//
// LVGL thread only, except padColor()'s inputs, which are plain values.
#pragma once

#include "lvgl.h"

#include "ChoirEngine.hpp"

#include <cstdint>

namespace choir {

enum class Param : uint8_t { Vowel, Size, Hall, Key, Count };

struct UiState {
    Param param = Param::Vowel;
    float vowel = 0.42f;
    int size = 3;
    float hall = 0.45f;
    int key = 0;
    int scale = 0;
    int chordPad = -1, bassPad = -1;
    float open = 0;                    ///< what the knob adds to the held pads, 0..1
    bool opening = false;              ///< the knob is doing that now
    const char* hint = nullptr;        ///< one line under the top, or none
};

struct UiEvents {
    void (*vowel)(float v);            ///< a finger drawn across the stage: 0 left .. 1 right
    void (*nextScale)();               ///< a tap on the key
    void (*nextSize)();                ///< a tap on the choir's name
};

lv_obj_t* uiCreate(lv_obj_t* parent, const UiEvents& ev);
/// The tree is gone.
void uiForget();
/// Every frame: the mouths and what the top line says.
void uiFrame(const UiState& s, const Mouth mouths[kGroups]);
/// The setting shows for a while.
void uiShowParam();

/// 0xRRGGBB of a vowel 0..4: the lips and the pads.
uint32_t vowelColor(float v);
uint32_t scaleColor(uint32_t c, float k);

} // namespace choir
