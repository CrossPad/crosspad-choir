// SPDX-License-Identifier: GPL-3.0-or-later
#include "ChoirEngine.hpp"

#include "ChoirHarmony.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace choir {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kTick = 32;              // half-rate samples a control step: 1.45 ms at 44.1 kHz, the board's block
constexpr int kSingers = 24;
constexpr int kChoirSingers = 12;      // slots 0..11: part * 3 + k; 12..23: the solo notes'
constexpr int kTable = 1024;
constexpr int kTables = 10;            // half an octave each, from MIDI 36 up
constexpr int kHarm = 24;              // harmonics the loudness estimate looks at
constexpr float kAir = 0.05f;          // past the filters: the breath above the formants
constexpr float kOut = 0.5f;           // four full voices leave the headphones room
constexpr float kCeiling = 0.50f;      // the limiter's
constexpr float kDen = 1e-18f;
constexpr float kFine = 4096.0f;       // the source tables' steps to 1; their peak stays under 8

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

inline float sin2pi(float p)
{
    const float x = 2.0f * p - 1.0f;
    float y = 4.0f * x * (1.0f - std::fabs(x));
    y = 0.225f * (y * std::fabs(y) - y) + y;
    return -y;
}

/// cos(w) for 0..2 rad, within 1e-5: a resonator's place rests on it.
inline float cosw(float w)
{
    const float q = w * w;
    return 1.0f + q * (-0.5f + q * (4.1666667e-2f + q * (-1.3888889e-3f + q * (2.4801587e-5f - q * 2.7557319e-7f))));
}
/// exp(-x) for small x >= 0.
inline float expn(float x) { return 1.0f - x * (1.0f - x * (0.5f - x * (0.16666667f - x * 0.041666667f))); }

inline float exp2fast(float x)
{
    const int i = (int)(x + 64.0f) - 64;               // floor for x > -64
    const float f = x - (float)i;
    const float m = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    union { uint32_t u; float f; } b;
    b.u = (uint32_t)(i + 127) << 23;
    return m * b.f;
}
inline float midiHz(float m) { return 440.0f * exp2fast((m - 69.0f) * (1.0f / 12.0f)); }

struct Rng {
    uint32_t s = 0x2545F491u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float unit() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
    float bi() { return unit() * 2.0f - 1.0f; }
};

enum class Onset : uint8_t {
    None,      // move there without a new syllable
    Hum,       // lips closed, opening slowly: mmm-ah
    Plain,     // breath, then the vowel
    M,         // a quick closed-lips ma
    B,         // lips burst
    D,         // tongue burst
};

/// Where a singer goes once their own reaction time is over.
struct Order {
    float midi = 60.0f;
    float glide = 0.0f;                // time constant, s
    Onset onset = Onset::None;
    uint8_t group = 0;
    bool fresh = false;                // was silent when asked
};

struct Singer {
    // Render state.
    uint32_t phase = 0, inc = 0;
    float z = 0, x1 = 0, x2 = 0;
    float y1[kFormants] = {}, y2[kFormants] = {};
    float a1[kFormants] = {}, a2[kFormants] = {}, b[kFormants] = {};
    float tilt = 0.3f, breath = 0;
    float amp = 0, ampStep = 0;
    float gl = 0, gr = 0;
    const int16_t* tab = nullptr;
    const int16_t* tabOld = nullptr;

    // Who they are; drawn once.
    float pan = 0, cents = 0, throat = 1, throat2 = 1, react = 0, vibRate = 1, vibPhase = 0;

    // What they are doing.
    bool on = false;                   // sounds, or is about to
    uint8_t group = 0;
    Order order;
    int wait = -1;                     // ticks until the order counts; -1 = none
    float midi = 60, target = 60, glideK = 1;
    float scoop = 0;                   // semitones under the note at the onset
    Onset onset = Onset::None;
    float t = 0;                       // s since the onset
    float vibAge = 0;                  // s since the last move
    float vibWait = 0.5f;
    float shut = 0, locus = 0, burst = 0;
    float comp = 1;                    // makes every note and vowel as loud as the next
    float jit = 0, jitTo = 0, shim = 0, shimTo = 0, wander = 0, wanderTo = 0;
    uint16_t dice = 0;
    float shownMidi = 60;
};

struct Group {
    bool gate = false, held = false;
    int pad = -1;                      // whose pressure opens the mouth
    float midi = 60;
    float loud = 0.8f, loudS = 0.8f;
    float vowel = 1.7f, effort = 0, side = 0;
    float age = 0, off = 10.0f;        // s since the hit / since the release
    uint16_t hits = 0;
    int n = 0;
    bool moves = false;                // the vowel is on its way
};

/// The hall: eight lines, a Hadamard mix, a one-pole in each.
struct Hall {
    static constexpr int kN = 8;
    static constexpr int kMax = 1600;  // samples a line, enough for a 48 kHz output's half
    std::unique_ptr<float[]> mem;
    int len[kN] = {}, pos[kN] = {};
    float lp[kN] = {}, g[kN] = {};
    std::unique_ptr<float[]> ap;       // two diffusers a side
    static constexpr int kAp = 256;
    int apLen[4] = {}, apPos[4] = {};
    float damp = 0.4f;

    bool init(float sr)
    {
        static constexpr float ms[kN] = {23.3f, 27.1f, 31.7f, 36.1f, 41.3f, 46.9f, 53.3f, 59.9f};
        static constexpr float am[4] = {4.7f, 8.3f, 5.3f, 9.1f};
        if (!mem) mem.reset(new (std::nothrow) float[kN * kMax]);
        if (!ap) ap.reset(new (std::nothrow) float[4 * kAp]);
        if (!mem || !ap) return false;
        std::fill_n(mem.get(), kN * kMax, 0.0f);
        std::fill_n(ap.get(), 4 * kAp, 0.0f);
        for (int i = 0; i < kN; ++i) {
            len[i] = std::min(kMax, (int)(ms[i] * 0.001f * sr) | 1);
            pos[i] = 0;
            lp[i] = 0;
        }
        for (int i = 0; i < 4; ++i) {
            apLen[i] = std::min(kAp, (int)(am[i] * 0.001f * sr) | 1);
            apPos[i] = 0;
        }
        damp = 1.0f - std::exp(-2.0f * kPi * 3800.0f / sr);
        return true;
    }
    void setDecay(float sec, float sr)
    {
        for (int i = 0; i < kN; ++i) g[i] = exp2fast(-9.9657843f * (float)len[i] / (sec * sr)) * 0.35355339f;
    }
    void diffuse(int i, float* x)
    {
        float* m = ap.get() + i * kAp;
        int at = apPos[i];
        const int end = apLen[i];
        for (int n = 0; n < kTick; ++n) {
            const float d = m[at], v = x[n] - 0.6f * d;
            m[at] = v;
            if (++at >= end) at = 0;
            x[n] = d + 0.6f * v;
        }
        apPos[i] = at;
    }
    /// A tick, a line at a time: every line is longer than one. @p in is used up.
    void run(float* inL, float* inR, float* outL, float* outR)
    {
        diffuse(0, inL);
        diffuse(1, inL);
        diffuse(2, inR);
        diffuse(3, inR);
        float v[kN][kTick];
        for (int i = 0; i < kN; ++i) {
            const float* m = mem.get() + i * kMax;
            int at = pos[i];
            float z = lp[i];
            for (int n = 0; n < kTick; ++n) {
                z += damp * (m[at] - z);
                v[i][n] = z;
                if (++at >= len[i]) at = 0;
            }
            lp[i] = z;
        }
        for (int n = 0; n < kTick; ++n) {
            outL[n] = v[0][n] - v[2][n] + v[4][n] - v[6][n];
            outR[n] = v[1][n] - v[3][n] + v[5][n] - v[7][n];
        }
        for (int h = 1; h < kN; h <<= 1) {
            for (int i = 0; i < kN; i += h << 1) {
                for (int j = i; j < i + h; ++j) {
                    float *a = v[j], *b = v[j + h];
                    for (int n = 0; n < kTick; ++n) {
                        const float x = a[n], y = b[n];
                        a[n] = x + y;
                        b[n] = x - y;
                    }
                }
            }
        }
        for (int i = 0; i < kN; ++i) {
            float* m = mem.get() + i * kMax;
            const float* in = (i & 1) ? inR : inL;
            const float k = g[i];
            int at = pos[i];
            for (int n = 0; n < kTick; ++n) {
                m[at] = v[i][n] * k + in[n] + kDen;
                if (++at >= len[i]) at = 0;
            }
            pos[i] = at;
        }
    }
};

/// Two samples out for one in, a block at a time: a half-band filter, 16 taps
/// on the odd phase.
template <int N>
struct Up2 {
    static constexpr int kPairs = 8, kPast = 2 * kPairs - 1;
    float h[kPast + N] = {};           // the last 15, then the block
    float c[kPairs] = {};
    void init()
    {
        std::memset(h, 0, sizeof h);
        float sum = 0;
        for (int j = 0; j < kPairs; ++j) {
            const float x = (float)j + 0.5f;
            const float w = 0.42f + 0.5f * std::cos(kPi * x / (kPairs + 0.25f)) + 0.08f * std::cos(2 * kPi * x / (kPairs + 0.25f));
            c[j] = std::sin(kPi * x) / (kPi * x) * w;
            sum += 2 * c[j];
        }
        for (float& v : c) v /= sum;
    }
    /// The block is in h + kPast; every other float of @p out, from the first.
    void run(float* out)
    {
        const float c0 = c[0], c1 = c[1], c2 = c[2], c3 = c[3], c4 = c[4], c5 = c[5], c6 = c[6], c7 = c[7];
        const float* m = h + kPast - kPairs;
        for (int i = 0; i < N; ++i, ++m, out += 4) {
            out[0] = m[0];
            float s = c0 * (m[1] + m[0]);
            s += c1 * (m[2] + m[-1]);
            s += c2 * (m[3] + m[-2]);
            s += c3 * (m[4] + m[-3]);
            s += c4 * (m[5] + m[-4]);
            s += c5 * (m[6] + m[-5]);
            s += c6 * (m[7] + m[-6]);
            s += c7 * (m[8] + m[-7]);
            out[2] = s;
        }
        std::memmove(h, h + N, kPast * sizeof(float));
    }
};

} // namespace

struct ChoirEngine::Impl {
    explicit Impl(ChoirEngine& o) : e(o) {}
    ChoirEngine& e;
    float sr = 22050, dt = kTick / 22050.0f;

    int16_t table[kTables][kTable + 1];   // 16 bits: all ten fit the board's internal RAM
    float harm[kHarm + 1];             // the source's harmonics, RMS 1 together
    float lowA[kVowels][kFormants], highA[kVowels][kFormants];   // the filters' gains

    Singer s[kSingers];
    Group g[kGroups];
    Hall hall;
    Up2<kTick> upL, upR;
    Rng rng;

    float noise[256 + kTick] = {};     // a ring, its start repeated past its end
    int noisePos = 0;

    uint32_t seen[16] = {};
    bool down[16] = {};
    int held[4] = {}, nHeld = 0;       // chord pads, oldest first
    int voiced[kParts] = {};           // the chord's notes; 0 = nothing sung yet
    int size = 3, key = 0, scale = 0;
    float sinceHit[2] = {10, 10};
    Onset lastOnset[2] = {Onset::Plain, Onset::Plain};
    bool flip = false;                 // b, d, b, d
    float norm = 0.3f, hallNow = -1, wet = 0;
    uint32_t tickNo = 0;

    float dry[2][kTick] = {}, late[2][kTick] = {};
    float hp[2] = {}, limG = 1;
    float out[4 * kTick] = {};
    int outPos = 2 * kTick;            // frames of out[] already given away

    // ── set-up ─────────────────────────────────────────────────────────────

    void prepare(float rate)
    {
        sr = rate * 0.5f;
        dt = kTick / sr;
        makeSource();
        for (int v = 0; v < kVowels; ++v) {
            for (int i = 0; i < kFormants; ++i) {
                /* The pulse falls 6 dB an octave by itself; the tables give the
                 * voice as heard, so the filters make up for it. Neighbours
                 * have opposite signs, or they would cancel between them. */
                const float sign = (i & 1) ? -1.0f : 1.0f;
                lowA[v][i] = sign * std::pow(10.0f, kLow[v].db[i] / 20.0f) * kLow[v].hz[i] / kLow[v].hz[0];
                highA[v][i] = sign * std::pow(10.0f, kHigh[v].db[i] / 20.0f) * kHigh[v].hz[i] / kHigh[v].hz[0];
            }
        }
        for (int i = 0; i < kSingers; ++i) {
            Singer& q = s[i];
            q = Singer{};
            q.tab = table[4];
            q.phase = rng.next();
            /* Three on a note: one near the middle, one a side. The parts stand
             * as on the screen, the low voices left, the high right. */
            const int k = i % 3;
            const float seat = i < kChoirSingers ? 0.3f * (float)(i / 3) - 0.45f : 0.22f * (float)(i / 3 % 4) - 0.33f;
            q.pan = clampf(seat + 0.32f * (float)(k - 1) + 0.08f * rng.bi(), -0.9f, 0.9f);
            const float a = (q.pan + 1.0f) * 0.25f * kPi;
            q.gl = std::cos(a);
            q.gr = std::sin(a);
            q.cents = (float)(k - 1) * 6.0f + 3.5f * rng.bi();
            q.throat = 1.0f + 0.022f * (float)((k * 2 + i / 3) % 3 - 1) + 0.012f * rng.bi();
            q.throat2 = 1.0f + 0.025f * rng.bi();
            q.react = (k == 0 ? 0.0f : 0.35f + 0.65f * rng.unit());
            q.vibRate = 1.0f + 0.09f * rng.bi();
            q.vibPhase = rng.unit();
        }
        for (Group& q : g) q = Group{};
        upL.init();
        upR.init();
        outPos = 2 * kTick;
        std::memset(voiced, 0, sizeof voiced);
        nHeld = 0;
        hallNow = -1;
        /* The press counts belong to the engine and outlive this state: what
         * was played before is not a new hit, and a pad held across the gap
         * waits for its next press. */
        for (int p = 0; p < 16; ++p) {
            seen[p] = e.pad_[p].load(std::memory_order_acquire) >> 8;
            down[p] = false;
        }
    }

    /* One period of the glottal flow's derivative: the folds open for 62 % of
     * it, smoothly, and snap shut. Its harmonics, cut at 10 kHz for the top
     * note of each table. */
    void makeSource()
    {
        static constexpr int kMaxH = 160;
        std::unique_ptr<float[]> re(new (std::nothrow) float[kMaxH + 1]()), im(new (std::nothrow) float[kMaxH + 1]());
        std::unique_ptr<float[]> sine(new (std::nothrow) float[kTable]), wave(new (std::nothrow) float[kTable]());
        if (!re || !im || !sine || !wave) return;
        for (int i = 0; i < kTable; ++i) sine[i] = std::sin(2 * kPi * (float)i / kTable);
        const float tp = 0.42f, tn = 0.20f;
        for (int i = 0; i < kTable; ++i) {
            const float t = (float)i / kTable;
            float v = 0;
            if (t < tp) v = 0.5f * kPi / tp * std::sin(kPi * t / tp);
            else if (t < tp + tn) v = -0.5f * kPi / tn * std::sin(0.5f * kPi * (t - tp) / tn);
            for (int h = 1; h <= kMaxH; ++h) {
                re[h] += v * sine[(i * h + kTable / 4) & (kTable - 1)];
                im[h] += v * sine[(i * h) & (kTable - 1)];
            }
        }
        float p = 0;
        for (int h = 1; h <= kMaxH; ++h) p += re[h] * re[h] + im[h] * im[h];
        const float k = std::sqrt(2.0f / p);          // RMS 1
        for (int h = 1; h <= kMaxH; ++h) {
            re[h] *= k;
            im[h] *= k;
        }
        for (int h = 1; h <= kHarm; ++h) harm[h] = std::sqrt(0.5f * (re[h] * re[h] + im[h] * im[h]));
        int done = 0;
        for (int l = kTables - 1; l >= 0; --l) {
            const float top = midiHz(36.0f + 6.0f * (float)(l + 1) + 1.0f);
            const int n = std::min(kMaxH, (int)(0.46f * sr / top));
            for (int h = done + 1; h <= n; ++h) {
                for (int i = 0; i < kTable; ++i) {
                    wave[i] += re[h] * sine[(i * h + kTable / 4) & (kTable - 1)] + im[h] * sine[(i * h) & (kTable - 1)];
                }
            }
            done = std::max(done, n);
            for (int i = 0; i < kTable; ++i) table[l][i] = (int16_t)clampf(wave[i] * kFine, -32000.0f, 32000.0f);
            table[l][kTable] = table[l][0];
        }
    }

    // ── who sings what ─────────────────────────────────────────────────────

    void order(Singer& q, int group, float midi, Onset on, float glide, float spread)
    {
        q.order.midi = midi;
        q.order.glide = glide;
        q.order.onset = on;
        q.order.group = (uint8_t)group;
        q.order.fresh = !q.on || q.amp < 0.004f;
        /* The first of a note is on time, or a tap would feel late. */
        q.wait = (int)(q.react * spread * (0.7f + 0.6f * rng.unit()) / dt);
        q.on = true;
        q.group = (uint8_t)group;
    }

    void begin(Singer& q)
    {
        const Order& o = q.order;
        q.wait = -1;
        q.target = o.midi;
        q.glideK = o.glide <= 0 ? 1.0f : 1.0f - expn(std::min(0.5f, dt / o.glide));
        const float jump = std::fabs(o.midi - q.midi);
        if (o.fresh) {
            q.midi = o.midi;
            q.scoop = o.onset == Onset::Hum || o.onset == Onset::Plain ? 0.35f + 0.6f * rng.unit() : 0.15f + 0.2f * rng.unit();
            for (int i = 0; i < kFormants; ++i) q.y1[i] = q.y2[i] = 0;
        }
        if (o.onset != Onset::None) {
            q.onset = o.onset;
            q.t = 0;
            q.burst = 0;
        }
        if (o.fresh || o.onset != Onset::None || jump > 0.5f) {
            q.vibAge = 0;
            q.vibWait = 0.35f + 0.4f * rng.unit();
        }
        q.dice = 0;                                    // the loudness for the new note, now
    }

    /// @p row 0 = the chords, 1 = the solo notes: each has its own rhythm.
    Onset onsetFor(uint8_t vel, int row)
    {
        const float since = sinceHit[row];
        sinceHit[row] = 0;
        if (since < 0.05f) return lastOnset[row];      // fingers of one chord say one syllable
        const bool quick = since < 0.33f;
        Onset o;
        if (vel < 45) {
            o = Onset::Hum;
        } else if (vel <= 100) {
            o = quick ? Onset::M : Onset::Plain;
        } else {
            flip = !quick || !flip;                    // b first, then d, b, d...
            o = flip ? Onset::B : Onset::D;
        }
        return lastOnset[row] = o;
    }
    static float loudness(uint8_t vel) { return 0.5f + 0.5f * (float)vel / 127.0f; }
    static bool spoken(Onset o) { return o == Onset::M || o == Onset::B || o == Onset::D; }
    static float spreadFor(Onset o) { return o == Onset::Hum ? 0.09f : o == Onset::Plain ? 0.045f : 0.014f; }

    int soloWant() const
    {
        int notes = 0;
        for (int i = kParts; i < kGroups; ++i) notes += g[i].gate;
        return std::max(1, std::min((int)kSizeDefs[size].singers, (kSingers - kChoirSingers) / std::max(1, notes)));
    }

    float soloNote(int pad, int k) const
    {
        return (float)(soloMidi(key, scale, size, pad) + (k == 2 ? kSizeDefs[size].below : 0));
    }

    void soloHit(int pad, uint8_t vel)
    {
        const Onset on = onsetFor(vel, 1);
        Group& q = g[pad];
        q.gate = q.held = true;
        q.pad = pad;
        q.age = 0;
        q.loud = loudness(vel);
        q.midi = soloNote(pad, 0);
        ++q.hits;
        const int want = soloWant();
        int have = 0;
        const float spread = spreadFor(on);
        for (int i = kChoirSingers; i < kSingers; ++i) {
            if (s[i].on && s[i].group == pad) order(s[i], pad, soloNote(pad, have), on, 0.02f, spread), ++have;
        }
        while (have < want) {
            const int i = recruit(pad, q.midi);
            if (i < 0) break;
            Singer& v = s[i];
            const bool sounding = v.on && v.amp > 0.004f;
            const float far = std::fabs(v.midi - q.midi);
            /* Someone who has just let a note go carries on into this one: a
             * melody is sung on one breath, unless the hit asks for a syllable. */
            const Onset o = sounding && on == Onset::Plain ? Onset::None : on;
            order(v, pad, soloNote(pad, have), o, spoken(on) ? 0.012f : 0.035f + 0.003f * std::min(far, 12.0f), spread);
            ++have;
        }
    }

    bool gated(const Singer& q) const { return q.group < kGroups && g[q.group].gate; }

    /// The next singer for a solo note: one letting go (the nearest), a silent
    /// one, one of a note that has several.
    int recruit(int pad, float midi)
    {
        int best = -1;
        float far = 1e9f;
        for (int i = kChoirSingers; i < kSingers; ++i) {
            if (!s[i].on || gated(s[i]) || s[i].group >= kGroups || g[s[i].group].off > 0.25f) continue;
            const float d = std::fabs(s[i].midi - midi);
            if (d < far) { far = d; best = i; }
        }
        if (best >= 0) return best;
        for (int i = kChoirSingers; i < kSingers; ++i) {
            if (!s[i].on) return i;
        }
        float low = 1e9f;
        for (int i = kChoirSingers; i < kSingers; ++i) {
            if (!gated(s[i]) && s[i].amp < low) { low = s[i].amp; best = i; }
        }
        if (best >= 0) return best;
        int count[kGroups] = {};
        for (int i = kChoirSingers; i < kSingers; ++i) ++count[s[i].group];
        int most = 1;
        for (int i = kSingers - 1; i >= kChoirSingers; --i) {
            if (s[i].group != pad && count[s[i].group] > most) { most = count[s[i].group]; best = i; }
        }
        return best;
    }

    void chord(Onset on, float glide, float loud)
    {
        const int upper = held[nHeld - 1], low = held[0];
        int up[3], root[3], next[kParts];
        chordTones(key, scale, upper, up);
        chordTones(key, scale, low, root);
        voiceLead(voiced, up, root[0], kSizeDefs[size], next);
        for (int p = 0; p < kParts; ++p) {
            Group& q = g[p];
            q.pad = p == 0 ? low : upper;
            q.gate = q.held = true;
            if (loud > 0) q.loud = loud;
            if (on != Onset::None) {
                q.age = 0;
                ++q.hits;
            }
            q.midi = (float)next[p];
            for (int k = 0; k < 3; ++k) {
                Singer& v = s[p * 3 + k];
                if (k >= kSizeDefs[size].singers) continue;
                const bool sounding = v.on && v.amp > 0.004f;
                order(v, p, q.midi, sounding || on != Onset::None ? on : Onset::Plain, glide, on == Onset::None ? 0.06f : spreadFor(on));
            }
            voiced[p] = next[p];
            e.partMidi_[p].store(next[p], std::memory_order_relaxed);
        }
        e.chordPad_.store(upper, std::memory_order_relaxed);
        e.bassPad_.store(low, std::memory_order_relaxed);
    }

    void chordHit(int pad, uint8_t vel)
    {
        const Onset hit = onsetFor(vel, 0);
        const bool singing = nHeld > 0 || g[0].off < 0.45f;
        for (int i = 0; i < nHeld; ++i) {
            if (held[i] != pad) continue;
            std::copy(held + i + 1, held + nHeld, held + i);
            --nHeld;
            break;
        }
        held[nHeld++] = pad;
        const Onset on = singing && hit == Onset::Plain ? Onset::None : hit;
        chord(on, spoken(on) ? 0.014f : 0.075f, loudness(vel));
    }

    void padUp(int pad)
    {
        if (pad >= kParts) {
            g[pad].held = false;
            return;
        }
        const int upper = nHeld ? held[nHeld - 1] : -1, low = nHeld ? held[0] : -1;
        for (int i = 0; i < nHeld; ++i) {
            if (held[i] != pad) continue;
            std::copy(held + i + 1, held + nHeld, held + i);
            --nHeld;
            break;
        }
        if (nHeld == 0) {
            for (int p = 0; p < kParts; ++p) g[p].held = false;
            e.chordPad_.store(-1, std::memory_order_relaxed);
            e.bassPad_.store(-1, std::memory_order_relaxed);
        } else if (held[nHeld - 1] != upper || held[0] != low) {
            chord(Onset::None, 0.075f, 0);
        }
    }

    void retune(bool newChoir)
    {
        /* Another key: everyone slides over. Another choir: a new breath. */
        const Onset on = newChoir ? Onset::M : Onset::None;
        const float glide = newChoir ? 0.012f : 0.09f;
        if (newChoir) std::memset(voiced, 0, sizeof voiced);
        if (nHeld) chord(on, glide, 0);
        for (int p = 0; p < kParts; ++p) {
            for (int k = kSizeDefs[size].singers; k < 3; ++k) {
                if (s[p * 3 + k].on) s[p * 3 + k].group = 255;      // sent home
            }
        }
        for (int pad = kParts; pad < kGroups; ++pad) {
            if (!g[pad].gate) continue;
            g[pad].midi = soloNote(pad, 0);
            int k = 0;
            for (int i = kChoirSingers; i < kSingers; ++i) {
                if (!s[i].on || s[i].group != pad) continue;
                if (k >= kSizeDefs[size].singers) { s[i].group = 255; continue; }
                order(s[i], pad, soloNote(pad, k), on, glide, 0.02f);
                ++k;
            }
            for (; k < soloWant(); ++k) {
                const int i = recruit(pad, g[pad].midi);
                if (i < 0) break;
                order(s[i], pad, soloNote(pad, k), on, glide, 0.02f);
            }
        }
    }

    // ── control: once a tick ───────────────────────────────────────────────

    void readControls()
    {
        const int wantSize = std::max(0, std::min(kSizes - 1, e.size_.load(std::memory_order_relaxed)));
        const int ks = e.key_.load(std::memory_order_relaxed);
        const int wantKey = (ks & 15) % 12, wantScale = (ks >> 4) % kScales;
        if (wantSize != size || wantKey != key || wantScale != scale) {
            const bool newChoir = wantSize != size;
            size = wantSize;
            key = wantKey;
            scale = wantScale;
            retune(newChoir);
        }
        for (int p = 0; p < 16; ++p) {
            const uint32_t w = e.pad_[p].load(std::memory_order_acquire);
            if (w >> 8 != seen[p]) {
                seen[p] = w >> 8;
                const uint8_t vel = (uint8_t)((w >> 1) & 127);
                if (p < kParts) chordHit(p, vel);
                else soloHit(p, vel);
                down[p] = true;
            }
            if (down[p] && !(w & 1)) {
                down[p] = false;
                padUp(p);
            }
        }
        sinceHit[0] += dt;
        sinceHit[1] += dt;

        const float hw = clampf(e.hall_.load(std::memory_order_relaxed), 0, 1);
        if (hallNow < 0 || std::fabs(hw - hallNow) > 1e-4f) {
            hallNow = hallNow < 0 ? hw : hallNow + (hw - hallNow) * 0.04f;
            hall.setDecay(0.7f * exp2fast(2.7f * hallNow), sr);
        }
    }

    void groups()
    {
        const float base = clampf(e.vowel_.load(std::memory_order_relaxed), 0, 1) * 4.0f;
        int count[kGroups] = {};
        for (const Singer& v : s) {
            if (v.on && v.group < kGroups) ++count[v.group];
        }
        float power = 0;
        for (int i = 0; i < kGroups; ++i) {
            Group& q = g[i];
            q.n = count[i];
            q.age += dt;
            /* A tap is still a whole syllable. */
            if (q.gate && !q.held && q.age > 0.13f) {
                q.gate = false;
                q.off = 0;
            }
            if (!q.gate) q.off += dt;
            const float raw = q.pad < 0 ? 0.0f : (float)e.press_[q.pad].load(std::memory_order_relaxed);
            const float p = q.gate ? clampf((raw - 14.0f) / 226.0f, 0, 1) : q.effort;
            q.effort += (p - q.effort) * (1.0f - expn(dt / 0.045f));
            /* Left alone, a held note opens and swells a little by itself. */
            const float bloom = q.gate ? clampf((q.age - 0.25f) / 1.6f, 0, 1) : 0;
            const float open = std::min(4.0f, base + 0.35f * bloom);
            /* Pressure goes over half of what is left to the widest vowel: at
             * the hardest press the vowel that is set still makes a difference. */
            const float side = q.pad < 0 || !q.gate ? q.side : clampf(e.pan_[q.pad].load(std::memory_order_relaxed), -1, 1);
            q.side += (side - q.side) * (1.0f - expn(dt / 0.045f));
            const float v = clampf(open + 0.6f * (4.0f - open) * p + 1.8f * q.side, 0, 4);
            q.moves = std::fabs(v - q.vowel) > 0.05f;
            q.vowel += (v - q.vowel) * (1.0f - expn(dt / 0.05f));
            const float l = q.loud * (1.0f + 0.12f * bloom) * (1.0f + 0.45f * q.effort);
            q.loudS += (l - q.loudS) * (1.0f - expn(dt / 0.03f));
            if (q.gate) power += i < kParts ? 1.0f : 1.7f;
        }
        /* The more notes, the softer each, so sixteen pads are only a little
         * louder than one; with nothing held the tails keep their level. */
        if (power > 0) {
            const float want = 0.33f * exp2fast(-0.42f * std::log2(std::max(1.7f, power)));
            norm += (want - norm) * (1.0f - expn(dt / (want < norm ? 0.012f : 0.12f)));
        }
        wet += (0.10f + 0.62f * hallNow - wet) * 0.04f;
    }

    static void vowelAt(float v, float type, float hz[], float bw[], float a[], const Impl& d)
    {
        const int i = std::min(kVowels - 2, (int)v);
        const float f = v - (float)i;
        for (int k = 0; k < kFormants; ++k) {
            hz[k] = lerp(lerp(kLow[i].hz[k], kLow[i + 1].hz[k], f), lerp(kHigh[i].hz[k], kHigh[i + 1].hz[k], f), type);
            bw[k] = lerp(lerp(kLow[i].bw[k], kLow[i + 1].bw[k], f), lerp(kHigh[i].bw[k], kHigh[i + 1].bw[k], f), type);
            a[k] = lerp(lerp(d.lowA[i][k], d.lowA[i + 1][k], f), lerp(d.highA[i][k], d.highA[i + 1][k], f), type);
        }
    }

    /// How loud the note would come out of the filters: its first harmonics
    /// through them, lows counted a little less, as the ear does.
    static float estimate(const Impl& d, float f0, const float hz[], const float bw[], const float a[], float tiltHz)
    {
        float p = 0;
        for (int h = 1; h <= kHarm; ++h) {
            const float f = f0 * (float)h;
            if (f > 4200.0f) break;
            const float ff = f * f;
            float re = 0, im = 0;
            for (int k = 0; k < kFormants; ++k) {
                const float x = hz[k] * hz[k] - ff, y = bw[k] * f;
                const float m = a[k] * bw[k] / (x * x + y * y);
                if (k == 0) {                          // low pass: peak 1 at the centre
                    re += m * hz[0] * x;
                    im -= m * hz[0] * y;
                } else {                               // band pass
                    re += m * f * y;
                    im += m * f * x;
                }
            }
            const float w = d.harm[h] * d.harm[h] * ff / (ff + 160.0f * 160.0f) * tiltHz * tiltHz / (ff + tiltHz * tiltHz);
            p += w * (re * re + im * im);
        }
        return p;
    }

    void control(int idx)
    {
        Singer& q = s[idx];
        if (q.wait >= 0 && q.wait-- == 0) begin(q);
        const Size& z = kSizeDefs[size];
        const bool home = q.group >= kGroups;
        const Group& gr = g[home ? 0 : q.group];
        const bool gate = !home && gr.gate && (q.wait < 0 || !q.order.fresh);

        // ── the syllable ──
        q.t += dt;
        float shutTo = 0, locusTo = 0, ampK = 0.024f, art = 1, puff = 0;
        float shutK = 0.05f, locusK = 0.022f;
        switch (q.onset) {
        case Onset::Hum:
            shutTo = q.t < 0.13f ? 1.0f : 0.0f;
            shutK = q.t < 0.13f ? 0.004f : 0.11f;
            ampK = 0.055f;
            break;
        case Onset::M:
            shutTo = q.t < 0.06f ? 1.0f : 0.0f;
            shutK = q.t < 0.06f ? 0.004f : 0.016f;
            ampK = 0.009f;
            break;
        case Onset::B:
        case Onset::D: {
            const float hold = q.order.fresh ? 0.008f : 0.034f;   // the lips meet first if they were open
            const bool closed = q.t < hold;
            locusTo = closed ? 1.0f : 0.0f;
            locusK = closed ? 0.004f : (q.onset == Onset::B ? 0.018f : 0.026f);
            art = closed ? 0.05f : 1.0f;
            ampK = closed ? 0.007f : 0.005f;
            if (!closed) puff = expn(std::min(3.0f, (q.t - hold) / 0.006f));
            if (!closed && q.t - hold > 0.018f) puff = 0;
            break;
        }
        case Onset::Plain:
            puff = q.t < 0.09f ? 0.10f * (1.0f - q.t / 0.09f) : 0;
            break;
        case Onset::None:
            break;
        }
        q.shut += (shutTo - q.shut) * (1.0f - expn(std::min(1.5f, dt / shutK)));
        q.locus += (locusTo - q.locus) * (1.0f - expn(std::min(1.5f, dt / locusK)));

        // ── the small unsteadiness of a person ──
        if ((q.dice & 31) == 0) q.jitTo = rng.bi() * 0.07f, q.shimTo = rng.bi() * 0.06f;
        if ((q.dice & 255) == 0) q.wanderTo = rng.bi() * 0.06f;
        q.jit += (q.jitTo - q.jit) * 0.06f;
        q.shim += (q.shimTo - q.shim) * 0.06f;
        q.wander += (q.wanderTo - q.wander) * 0.008f;

        // ── pitch ──
        q.midi += (q.target - q.midi) * q.glideK;
        q.scoop *= 0.964f;
        q.vibAge += dt;
        const float bloom = clampf((q.vibAge - q.vibWait) / 0.9f, 0, 1);
        q.vibPhase += dt * z.vibHz * q.vibRate * (1.0f + q.wander);
        if (q.vibPhase >= 1.0f) q.vibPhase -= 1.0f;
        const float vib = bloom * sin2pi(q.vibPhase);
        const float midi = q.midi - q.scoop + 0.01f * (q.cents + z.vibCents * vib * (1.0f + 0.5f * gr.effort)) + q.jit + 0.6f * q.wander;
        q.shownMidi = midi;
        const float f0 = midiHz(midi);
        q.inc = (uint32_t)(f0 / sr * 4294967296.0f);
        const int16_t* tab = table[std::max(0, std::min(kTables - 1, (int)((midi - 36.0f) * (1.0f / 6.0f))))];
        if (tab != q.tab) {
            q.tabOld = q.tab;
            q.tab = tab;
        }

        // ── the mouth: every tick in a syllable, every other while it moves, else every fourth, the singers in turns ──
        const bool look = (q.dice & 15) == 0;
        if (((tickNo + (uint32_t)idx) & (gr.moves ? 1u : 3u)) == 0 || look || q.t < 0.12f) {
            float hz[kFormants], bw[kFormants], a[kFormants];
            const float type = z.type >= 0 ? z.type : clampf((q.midi - 52.0f) * (1.0f / 15.0f), 0, 1);
            const float vowel = clampf(gr.vowel + 2.0f * q.wander, 0, 4);
            vowelAt(vowel, type, hz, bw, a, *this);
            const float tr = z.tract * q.throat;
            const float tiltHz = 1500.0f + 2200.0f * clampf(gr.loudS - 0.45f, 0, 1.2f);
            for (int k = 0; k < kFormants; ++k) hz[k] *= k == 1 ? tr * q.throat2 : tr;
            /* A high note opens the throat until F1 sits on it: singers do,
             * and without it an "oo" up there would vanish. */
            const float steady = midiHz(q.midi);
            hz[0] = std::max(hz[0], steady * 1.04f);
            hz[1] = std::max(hz[1], hz[0] * 1.35f);
            bw[0] += 0.10f * steady;
            bw[1] += 0.05f * steady;
            if (look) {
                const float p = estimate(*this, steady, hz, bw, a, tiltHz);
                q.comp = clampf(0.62f / std::sqrt(p + 1e-9f), 0.25f, 8.0f);
            }
            if (q.locus > 0.002f) {
                const bool d = q.onset == Onset::D;
                hz[0] = lerp(hz[0], 230.0f, q.locus * 0.8f);
                hz[1] = lerp(hz[1], (d ? 1800.0f : 780.0f) * tr, q.locus);
                hz[2] = lerp(hz[2], (d ? 2900.0f : 2150.0f) * tr, q.locus);
            }
            if (q.shut > 0.002f) {
                hz[0] = lerp(hz[0], std::max(270.0f, steady * 1.04f), q.shut);
                for (int k = 1; k < kFormants; ++k) a[k] *= 1.0f - 0.95f * q.shut;
            }
            const float turn = kPi / sr;
            for (int k = 0; k < kFormants; ++k) {
                const float r = expn(bw[k] * turn);
                const float c = cosw(std::min(2.0f, 2.0f * hz[k] * turn));
                q.a1[k] = 2.0f * r * c;
                q.a2[k] = -r * r;
                /* Peak gain a[k]: a low pass for F1, so the body below it
                 * stays, a band pass for the rest. */
                if (k == 0) q.b[0] = a[0] * (1.0f - r) * std::sqrt(std::max(1e-6f, 1.0f - 2.0f * r * (2.0f * c * c - 1.0f) + r * r));
                else q.b[k] = a[k] * 0.5f * (1.0f - r * r);
            }
            q.tilt = 1.0f - expn(std::min(2.0f, 2.0f * kPi * tiltHz / sr));
        }
        ++q.dice;

        // ── breath and level ──
        q.breath = 0.022f + 0.02f * (1.0f - clampf(gr.loudS, 0, 1)) + puff * (q.onset == Onset::D ? 1.1f : 0.8f);
        const float w = !home && q.group >= kParts ? 1.25f : 1.0f;
        float to = 0;
        if (gate) {
            to = w * gr.loudS * q.comp * art * (1.0f + q.shim + 0.06f * vib) * (1.0f - 0.35f * q.shut) / std::sqrt((float)std::max(1, gr.n));
        } else {
            ampK = home ? 0.02f : (q.group < kParts ? 0.17f : 0.11f);
        }
        const float next = q.amp + (to - q.amp) * (1.0f - expn(std::min(1.0f, dt / ampK)));
        q.ampStep = (next - q.amp) * (1.0f / kTick);
        if (!gate && q.wait < 0 && q.amp < 2e-4f) {
            q.on = false;
            q.amp = q.ampStep = 0;
            q.onset = Onset::None;
            q.shut = q.locus = 0;
            for (int k = 0; k < kFormants; ++k) q.y1[k] = q.y2[k] = 0;
            q.x1 = q.x2 = q.z = 0;
        }
    }

    // ── sound ──────────────────────────────────────────────────────────────

    void sing(Singer& q, int idx, float* l, float* r)
    {
        if (q.tabOld) {
            /* Into the neighbour table over this tick. */
            render<true>(q, idx, l, r);
            q.tabOld = nullptr;
        } else {
            render<false>(q, idx, l, r);
        }
    }

    /// Two resonators at once over the tick, added into @p y.
    static void pair(Singer& q, int k, const float* __restrict u, const float* __restrict v, float* __restrict y)
    {
        const float bu = q.b[k], cu = q.a1[k], eu = q.a2[k], bv = q.b[k + 1], cv = q.a1[k + 1], ev = q.a2[k + 1];
        float p = q.y1[k], o = q.y2[k], r = q.y1[k + 1], w = q.y2[k + 1];
        for (int i = 0; i < kTick; i += 2) {
            o = bu * u[i] + eu * o + cu * p;
            w = bv * v[i] + ev * w + cv * r;
            y[i] += o + w;
            p = bu * u[i + 1] + eu * p + cu * o;
            r = bv * v[i + 1] + ev * r + cv * w;
            y[i + 1] += p + r;
        }
        q.y1[k] = p, q.y2[k] = o, q.y1[k + 1] = r, q.y2[k + 1] = w;
    }

    /* A stage at a time over the whole tick: all in one loop would need twice
     * the float registers the board's core has. */
    template <bool Cross>
    void render(Singer& q, int idx, float* __restrict l, float* __restrict r)
    {
        float xs[kTick + 2], d[kTick], y[kTick];
        {
            const int16_t* tab = q.tab;
            const int16_t* old = q.tabOld;
            const float tilt = q.tilt * (1.0f / kFine), keep = 1.0f - q.tilt, breath = q.breath;
            uint32_t ph = q.phase;
            const uint32_t inc = q.inc;
            float z = q.z;
            const float* air = noise + ((noisePos - idx * 9) & 255);   // its first kTick are there again past the end
            xs[0] = q.x2;
            xs[1] = q.x1;
            for (int i = 0; i < kTick; ++i) {
                const uint32_t at = ph >> 22;
                const float f = (float)(ph & 0x3FFFFF) * (1.0f / 4194304.0f);
                float v = (float)tab[at] + (float)(tab[at + 1] - tab[at]) * f;
                if (Cross) {
                    const float w = (float)old[at] + (float)(old[at + 1] - old[at]) * f;
                    v = w + (v - w) * ((float)(i + 1) * (1.0f / kTick));
                }
                ph += inc;
                z = z * keep + tilt * v;
                xs[i + 2] = z + breath * air[i];
            }
            q.phase = ph;
            q.z = z;
            q.x2 = xs[kTick];
            q.x1 = xs[kTick + 1];
        }
        const float* x = xs + 2;
        {
            const float b = q.b[4], c = q.a1[4], e = q.a2[4];
            float p = q.y1[4], o = q.y2[4];
            for (int i = 0; i < kTick; ++i) {
                const float u = x[i] - xs[i];
                d[i] = u;
                const float n = b * u + e * o + c * p;
                o = p, p = n;
                y[i] = n + kAir * u;
            }
            q.y1[4] = p, q.y2[4] = o;
        }
        pair(q, 0, x, d, y);
        pair(q, 2, d, d, y);
        const float gl = q.gl, gr = q.gr, step = q.ampStep;
        float amp = q.amp;
        for (int i = 0; i < kTick; ++i) {
            amp += step;
            const float v = y[i] * amp;
            l[i] += v * gl;
            r[i] += v * gr;
        }
        q.amp = amp;
    }

    void tick()
    {
        readControls();
        groups();
        noisePos = (noisePos + kTick) & 255;
        for (int i = 0; i < kTick; ++i) noise[noisePos + i] = rng.bi();
        if (noisePos == 0) std::memcpy(noise + 256, noise, kTick * sizeof(float));

        float l[kTick] = {}, r[kTick] = {};
        for (int i = 0; i < kSingers; ++i) {
            if (!s[i].on) continue;
            control(i);
            if (s[i].on) sing(s[i], i, l, r);
        }

        float peak = 0;
        const float dg = kOut * (1.0f - 0.35f * wet), wg = kOut * wet;
        float inL[kTick], inR[kTick], wl[kTick], wr[kTick];
        for (int i = 0; i < kTick; ++i) {
            l[i] *= norm;
            r[i] *= norm;
            inL[i] = l[i] * 0.35f;
            inR[i] = r[i] * 0.35f;
        }
        hall.run(inL, inR, wl, wr);
        for (int i = 0; i < kTick; ++i) {
            const float ol = l[i] * dg + wl[i] * wg, or_ = r[i] * dg + wr[i] * wg;
            hp[0] += 0.004f * (ol - hp[0]);            // no DC: a high pass at 14 Hz
            hp[1] += 0.004f * (or_ - hp[1]);
            late[0][i] = ol - hp[0];
            late[1][i] = or_ - hp[1];
            peak = std::max(peak, std::max(std::fabs(late[0][i]), std::fabs(late[1][i])));
        }

        /* A limiter that sees one tick ahead: dry[] is the tick before, and
         * the gain walks to what this one needs while that one goes out. */
        const float need = peak > kCeiling ? kCeiling / peak : 1.0f;
        const float ready = std::min(need, needNow);
        needNow = need;
        const float to = std::min(ready, limG + (1.0f - limG) * dt / 0.15f);
        const float st = (to - limG) * (1.0f / kTick);
        for (int i = 0; i < kTick; ++i) {
            limG += st;
            upL.h[upL.kPast + i] = dry[0][i] * limG;
            upR.h[upR.kPast + i] = dry[1][i] * limG;
        }
        upL.run(out);
        upR.run(out + 1);
        limG = to;
        for (float& v : out) v = clampf(v, -0.98f, 0.98f);
        std::memcpy(dry, late, sizeof dry);

        if ((tickNo & 3) == 0) show();
        ++tickNo;
    }
    float needNow = 1;

    void show()
    {
        float lv[kGroups] = {}, sh[kGroups] = {}, mi[kGroups] = {};
        int n[kGroups] = {};
        for (const Singer& v : s) {
            if (!v.on || v.group >= kGroups) continue;
            const int k = v.group;
            lv[k] += v.amp / v.comp;
            sh[k] = std::max(sh[k], std::max(v.shut, v.locus));
            if (n[k]++ == 0) mi[k] = v.shownMidi;
        }
        for (int k = 0; k < kGroups; ++k) {
            Shown& o = e.shown_[k];
            o.level.store(n[k] ? clampf(lv[k] / std::sqrt((float)n[k]), 0, 1) : 0.0f, std::memory_order_relaxed);
            o.vowel.store(g[k].vowel, std::memory_order_relaxed);
            o.shut.store(sh[k], std::memory_order_relaxed);
            if (n[k]) o.midi.store(mi[k], std::memory_order_relaxed);
            o.hits.store(g[k].hits, std::memory_order_relaxed);
        }
    }
};

ChoirEngine::ChoirEngine()
{
    for (auto& p : pad_) p.store(0, std::memory_order_relaxed);
    for (auto& p : press_) p.store(0, std::memory_order_relaxed);
    for (auto& p : pan_) p.store(0, std::memory_order_relaxed);
    for (auto& p : partMidi_) p.store(0, std::memory_order_relaxed);
}
ChoirEngine::~ChoirEngine() = default;

void ChoirEngine::unload() { d_.reset(); }

void ChoirEngine::padDown(int pad, uint8_t velocity)
{
    std::atomic<uint32_t>& w = pad_[pad & 15];
    uint32_t v = w.load(std::memory_order_relaxed);
    while (!w.compare_exchange_weak(v, (((v >> 8) + 1) << 8) | ((uint32_t)(velocity & 127) << 1) | 1u, std::memory_order_release,
                                    std::memory_order_relaxed)) {
    }
}

void ChoirEngine::padUp(int pad)
{
    pad_[pad & 15].fetch_and(~1u, std::memory_order_release);
}

void ChoirEngine::mouth(int i, Mouth& m) const
{
    const Shown& o = shown_[i];
    m.level = o.level.load(std::memory_order_relaxed);
    m.vowel = o.vowel.load(std::memory_order_relaxed);
    m.shut = o.shut.load(std::memory_order_relaxed);
    m.midi = o.midi.load(std::memory_order_relaxed);
    m.hits = o.hits.load(std::memory_order_relaxed);
}

void ChoirEngine::onPrepare(uint32_t, uint32_t sampleRate)
{
    if (!d_) d_ = makeFast<Impl>(*this);
    if (!d_) return;
    d_->prepare((float)sampleRate);
    if (!d_->hall.init(d_->sr)) d_.reset();
}

void ChoirEngine::process(const float*, float* out, uint32_t frames)
{
    if (!d_) {
        std::fill_n(out, frames * 2, 0.0f);
        return;
    }
    Impl& d = *d_;
    while (frames) {
        if (d.outPos >= 2 * kTick) {
            d.tick();
            d.outPos = 0;
        }
        const uint32_t n = std::min(frames, (uint32_t)(2 * kTick - d.outPos));
        std::memcpy(out, d.out + 2 * d.outPos, n * 2 * sizeof(float));
        out += 2 * n;
        d.outPos += (int)n;
        frames -= n;
    }
}

} // namespace choir
