// SPDX-License-Identifier: GPL-3.0-or-later
//
// The choir's sound: up to 24 singers, each a band-limited glottal pulse and
// some breath through five parallel formant filters, with a pitch, a vibrato,
// a throat and a sense of timing of their own; then a small hall.
//
// Twelve singers are the choir (four parts, three each) and follow the bottom
// row's chords, each part walking to the nearest note of the next chord. The
// other twelve are shared out among the solo pads. A singer is never cut: one
// who is needed elsewhere moves there, phase, filters and breath running on,
// so there is nothing that could click.
//
// The singers and the hall run at half the output rate (a voice has next to
// nothing above 10 kHz) and are brought up by a half-band filter at the end.
//
// Threads: the pads and the screen write atomics; process() is the render
// thread's; the screen reads the mouths back from atomics.
#pragma once

#include "FastRam.hpp"
#include "crosspad/audio/IAudioNode.hpp"

#include "ChoirTables.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

namespace choir {

/// What one mouth on the screen shows: a part of the choir (0..3) or the solo
/// note of a pad (4..15).
struct Mouth {
    float level = 0.0f;                ///< 0..1
    float vowel = 0.0f;                ///< 0 = u .. 4 = i
    float shut = 0.0f;                 ///< 1 = lips closed (a consonant, a hum)
    float midi = 60.0f;                ///< the pitch sung now, vibrato included
    uint16_t hits = 0;                 ///< counts the onsets
};

class ChoirEngine final : public crosspad::IAudioNode {
public:
    ChoirEngine();
    ~ChoirEngine() override;

    // ── Any thread ─────────────────────────────────────────────────────────
    /// Pad 0..3 = a chord, 4..15 = a solo note.
    void padDown(int pad, uint8_t velocity);
    void padUp(int pad);
    /// 0..255: opens the mouth.
    void setPressure(int pad, uint8_t p) { press_[pad & 15].store(p, std::memory_order_relaxed); }
    /// -1..1, the finger rolled to the pad's left or right: a darker or a brighter vowel.
    void setPan(int pad, float p) { pan_[pad & 15].store(p, std::memory_order_relaxed); }
    /// The vowel sung without pressure: 0 = u .. 1 = i.
    void setVowel(float v) { vowel_.store(v, std::memory_order_relaxed); }
    void setSize(int s) { size_.store(s, std::memory_order_relaxed); }
    void setHall(float h) { hall_.store(h, std::memory_order_relaxed); }
    void setKey(int key, int scale) { key_.store((uint16_t)(scale * 16 + key), std::memory_order_relaxed); }

    void mouth(int i, Mouth& m) const;
    /// The pads whose chord the upper three and the bass sing; -1 = none held.
    int chordPad() const { return chordPad_.load(std::memory_order_relaxed); }
    int bassPad() const { return bassPad_.load(std::memory_order_relaxed); }
    /// The notes the four parts were last sent to.
    int partMidi(int p) const { return partMidi_[p].load(std::memory_order_relaxed); }

    /// Gives the memory back. Only once no render can still be inside (some
    /// blocks after detach()); onPrepare() takes it again.
    void unload();

    // ── IAudioNode ─────────────────────────────────────────────────────────
    void process(const float* in, float* out, uint32_t frames) override;
    void onPrepare(uint32_t maxFrames, uint32_t sampleRate) override;
    const char* name() const override { return "Choir"; }

private:
    struct Impl;
    std::atomic<uint32_t> pad_[16];    // press count << 8 | velocity << 1 | down
    std::atomic<uint8_t> press_[16];
    std::atomic<float> pan_[16];
    std::atomic<float> vowel_{0.42f}, hall_{0.45f};
    std::atomic<int> size_{3};
    std::atomic<uint16_t> key_{0};

    struct Shown {
        std::atomic<float> level{0.0f}, vowel{0.0f}, shut{0.0f}, midi{60.0f};
        std::atomic<uint16_t> hits{0};
    };
    Shown shown_[kGroups];
    std::atomic<int> chordPad_{-1}, bassPad_{-1};
    std::atomic<int> partMidi_[kParts];

    FastPtr<Impl> d_;
};

} // namespace choir
