// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which note a pad is, and how the four parts walk from chord to chord: the
// bass takes the root nearest to where it stands, the upper three share out
// the triad so that together they move as little as their ranges allow.
#pragma once

#include "ChoirTables.hpp"

#include <cstdio>
#include <cstdlib>

namespace choir {

/// The tonic the solo rows start on: F3..E4.
inline int tonic(int key) { return key >= 5 ? 48 + key : 60 + key; }

/// Scale degree @p deg (0 = the tonic, 7 = an octave up) as a MIDI note.
inline int degreeMidi(int key, int scale, int deg)
{
    return tonic(key) + 12 * (deg / 7) + kScaleDefs[scale].step[deg % 7];
}
/// Solo pad 4..15 of @p size's choir.
inline int soloMidi(int key, int scale, int size, int pad)
{
    return degreeMidi(key, scale, pad - 4) + kSizeDefs[size].shift;
}
/// The triad of chord pad 0..3 as pitch classes: root, third, fifth.
inline void chordTones(int key, int scale, int pad, int pc[3])
{
    const int d = kScaleDefs[scale].chord[pad];
    for (int i = 0; i < 3; ++i) pc[i] = degreeMidi(key, scale, d + 2 * i) % 12;
}
inline bool isChordTone(int key, int scale, int pad, int midi)
{
    int pc[3];
    chordTones(key, scale, pad, pc);
    const int m = midi % 12;
    return m == pc[0] || m == pc[1] || m == pc[2];
}

/// "Am", "F", "G/C" (the bass held by another pad).
inline void chordName(int key, int scale, int pad, int bassPad, char* out, size_t n)
{
    int pc[3], b[3];
    chordTones(key, scale, pad, pc);
    chordTones(key, scale, bassPad, b);
    const int third = (pc[1] - pc[0] + 12) % 12, fifth = (pc[2] - pc[0] + 12) % 12;
    const char* q = third == 3 ? (fifth == 6 ? "dim" : "m") : (fifth == 8 ? "aug" : "");
    if (b[0] == pc[0]) std::snprintf(out, n, "%s%s", kKeyName[pc[0]], q);
    else std::snprintf(out, n, "%s%s/%s", kKeyName[pc[0]], q, kKeyName[b[0]]);
}

/// The next voicing (bass, tenor, alto, soprano) from @p prev; prev[0] <= 0
/// means nothing was sung yet. @p up = the triad of the upper three, @p root =
/// the bass's pitch class.
inline void voiceLead(const int prev[kParts], const int up[3], int root, const Size& z, int out[kParts])
{
    const bool first = prev[0] <= 0;
    const int span = z.upHi - z.upLo;
    const int home[kParts] = {(z.bassLo + z.bassHi) / 2, z.upLo + span / 4, z.upLo + span / 2, z.upLo + 3 * span / 4};

    /* A little past the range costs a little: cheaper than an octave's leap at
     * its edge, and the next chord brings the part back. */
    constexpr int kOver = 4;
    const auto past = [](int m, int lo, int hi) { return m < lo ? lo - m : m > hi ? m - hi : 0; };

    int best = 1 << 30;
    out[0] = z.bassLo;
    for (int m = z.bassLo - kOver; m <= z.bassHi + kOver; ++m) {
        if (m % 12 != root) continue;
        const int cost = 100 * (std::abs(m - (first ? home[0] : prev[0])) + past(m, z.bassLo, z.bassHi)) + std::abs(m - home[0]);
        if (cost < best) { best = cost; out[0] = m; }
    }

    static constexpr uint8_t perm[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    best = 1 << 30;
    const int lo = z.upLo - kOver, hi = z.upHi + kOver;
    for (const auto& p : perm) {
        for (int t = lo; t <= hi; ++t) {
            if (t % 12 != up[p[0]] || t <= out[0]) continue;
            /* Within an octave of each other there is one place a tone. */
            const int a = t + (up[p[1]] - up[p[0]] + 12) % 12, s = a + (up[p[2]] - up[p[1]] + 12) % 12;
            if (s > hi) continue;
            const int v[3] = {t, a, s};
            int sum = past(t, z.upLo, z.upHi) + past(s, z.upLo, z.upHi), far = 0, off = 0;
            for (int i = 0; i < 3; ++i) {
                const int d = std::abs(v[i] - (first ? home[i + 1] : prev[i + 1]));
                sum += d;
                if (d > far) far = d;
                off += std::abs(v[i] - home[i + 1]);
            }
            const int cost = 10000 * sum + 100 * far + off;
            if (cost < best) {
                best = cost;
                for (int i = 0; i < 3; ++i) out[i + 1] = v[i];
            }
        }
    }
}

} // namespace choir
