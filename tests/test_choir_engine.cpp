#include <catch2/catch_test_macros.hpp>

#include "ChoirEngine.hpp"
#include "PadTouch.hpp"
#include "ChoirHarmony.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace choir;

namespace {

constexpr double kPi = 3.14159265358979;

struct Run {
    ChoirEngine e;
    uint32_t rate;
    std::vector<float> all;            // stereo
    explicit Run(uint32_t r = 44100, float hall = 0.0f) : rate(r)
    {
        e.setHall(hall);
        e.onPrepare(64, r);
    }
    void go(double sec, uint32_t block = 64)
    {
        std::vector<float> b(block * 2);
        const size_t end = all.size() + (size_t)(sec * rate) * 2;
        while (all.size() < end) {
            e.process(nullptr, b.data(), block);
            all.insert(all.end(), b.begin(), b.end());
        }
    }
    size_t at(double sec) const { return std::min(all.size(), (size_t)(sec * rate) * 2); }
    double rms(double a, double b) const
    {
        double s = 0;
        for (size_t i = at(a); i < at(b); ++i) s += (double)all[i] * all[i];
        return std::sqrt(s / (double)(at(b) - at(a)));
    }
    float peak(double a = 0, double b = 1e6) const
    {
        float p = 0;
        for (size_t i = at(a); i < at(b); ++i) p = std::max(p, std::fabs(all[i]));
        return p;
    }
    /// Power at @p f, both sides together, over a..b, through a Hann window.
    double tone(double f, double a, double b) const
    {
        double re = 0, im = 0;
        const size_t i0 = at(a) / 2, n = at(b) / 2 - i0;
        for (size_t i = 0; i < n; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * kPi * (double)i / (double)n);
            const double x = (all[2 * (i0 + i)] + all[2 * (i0 + i) + 1]) * w, p = 2 * kPi * f * (double)i / rate;
            re += x * std::cos(p);
            im += x * std::sin(p);
        }
        return (re * re + im * im) / ((double)n * (double)n);
    }
    /// The loudest 2 ms above 7 kHz in a..b: where a click would be.
    double edge(double a, double b) const
    {
        const double w = 2 * kPi * 7000 / rate, c = std::cos(w), al = std::sin(w) / 1.4142;
        const double b0 = (1 + c) / 2 / (1 + al), b1 = -2 * b0, a1 = -2 * c / (1 + al), a2 = (1 - al) / (1 + al);
        double s[3][4] = {}, worst = 0, sum = 0;
        const size_t i0 = at(std::max(0.0, a - 0.02)) / 2, i1 = at(b) / 2, win = rate / 500;
        for (size_t i = i0; i < i1; ++i) {
            double x = all[2 * i] + all[2 * i + 1];
            for (auto& q : s) {
                const double y = b0 * x + b1 * q[0] + b0 * q[1] - a1 * q[2] - a2 * q[3];
                q[1] = q[0]; q[0] = x; q[3] = q[2]; q[2] = y;
                x = y;
            }
            sum += x * x;
            if ((i - i0) % win == win - 1) {
                if (i >= at(a) / 2) worst = std::max(worst, std::sqrt(sum / (double)win));
                sum = 0;
            }
        }
        return worst;
    }
};

double dB(double x) { return 20 * std::log10(std::max(x, 1e-12)); }
double hz(double midi) { return 440 * std::exp2((midi - 69) / 12); }

} // namespace

TEST_CASE("silent until a pad, silent again after")
{
    Run r(44100, 0.45f);
    r.go(0.5);
    REQUIRE(r.peak() < 1e-6f);
    r.e.padDown(0, 100);
    r.e.padDown(8, 100);
    r.go(1.0);
    REQUIRE(r.rms(1.0, 1.5) > 0.05);
    r.e.padUp(0);
    r.e.padUp(8);
    r.go(10.0);
    REQUIRE(dB(r.rms(11.0, 11.5)) < -80);
}

TEST_CASE("closed and opened again: silent, and the next press sings once")
{
    /* The app keeps one engine for the firmware's life and drops its sound
     * state at each close; the pads' press counts outlive that. */
    Run r(44100, 0.45f);
    for (int p = 0; p < 16; ++p) r.e.padDown(p, 100);
    r.go(0.3);
    REQUIRE(r.peak() > 0.01f);
    for (int p = 0; p < 16; ++p) r.e.padUp(p);
    r.go(0.5);
    r.e.unload();
    r.e.padDown(5, 100);               // a press while closed is nobody's note
    r.e.padUp(5);
    r.e.onPrepare(64, 44100);
    r.all.clear();
    r.go(2.0);
    REQUIRE(r.peak() < 1e-6f);
    Mouth m;
    for (int i = 0; i < kGroups; ++i) {
        r.e.mouth(i, m);
        REQUIRE(m.hits == 0);
    }

    r.e.padDown(8, 100);
    r.go(1.0);
    REQUIRE(r.rms(2.5, 3.0) > 0.02);
    r.e.mouth(8, m);
    REQUIRE(m.hits == 1);
    r.e.padUp(8);
    r.go(10.0);
    REQUIRE(dB(r.rms(12.5, 13.0)) < -80);
}

TEST_CASE("held through a close: not sung at the reopening, released without a sound")
{
    Run r(44100, 0.0f);
    r.e.padDown(1, 100);
    r.e.padDown(9, 100);
    r.go(0.3);
    r.e.unload();
    r.e.onPrepare(64, 44100);
    r.all.clear();
    r.go(0.5);
    r.e.padUp(1);
    r.e.padUp(9);
    r.go(0.5);
    REQUIRE(r.peak() < 1e-6f);
}

TEST_CASE("the output does not depend on the block size")
{
    Run a, b;
    a.e.padDown(1, 90);
    b.e.padDown(1, 90);
    a.go(0.5, 64);
    b.go(0.5, 7);
    const size_t n = std::min(a.all.size(), b.all.size());
    REQUIRE(std::equal(a.all.begin(), a.all.begin() + (long)n, b.all.begin()));
}

TEST_CASE("a press and release inside one block is still a syllable")
{
    Run r;
    r.go(0.1);
    r.e.padDown(6, 100);
    r.e.padUp(6);
    r.go(1.5);
    REQUIRE(dB(r.rms(0.13, 0.23)) > -30);
    REQUIRE(dB(r.rms(1.3, 1.5)) < -60);
}

TEST_CASE("in tune at both rates")
{
    for (uint32_t rate : {44100u, 48000u}) {
        Run r(rate);
        r.e.setSize(0);
        r.e.padDown(6, 90);
        r.go(3.0);
        const double f = hz(64);
        double best = 0, at = 0;
        for (double c = -60; c <= 60; c += 4) {
            const double p = r.tone(f * std::exp2(c / 1200), 1.0, 2.0);
            if (p > best) best = p, at = c;
        }
        INFO("rate " << rate << ": " << at << " cents off");
        REQUIRE(std::fabs(at) <= 25);
    }
}

TEST_CASE("each vowel's first two formants are where the table has them")
{
    struct Kind { int size; const Vowel* table; int octave; } kinds[] = {{4, kLow, -12}, {2, kHigh, 0}};
    for (const Kind& k : kinds) {
        for (int v = 0; v < kVowels; ++v) {
            /* A held note opens by 0.35 of a vowel. */
            const float base = v == kVowels - 1 ? 1.0f : std::max(0.0f, ((float)v - 0.35f) / 4);
            const float sung = std::min(4.0f, base * 4 + 0.35f);
            const int i = std::min(kVowels - 2, (int)sung);
            double want[3];
            for (int n = 0; n < 3; ++n) want[n] = k.table[i].hz[n] + (k.table[i + 1].hz[n] - k.table[i].hz[n]) * (sung - (float)i);
            /* Harmonics of many notes, each a sample of the envelope; the
             * source's 6 dB an octave taken out. */
            constexpr int kBin = 60;
            double sum[60] = {};
            int hits[60] = {};
            for (int key : {5, 8, 11, 2}) {
                for (int pad = 4; pad < 10; ++pad) {
                    const double f0 = hz(degreeMidi(key, 0, pad - 4) + k.octave);
                    if (f0 * 1.1 > want[0]) continue;
                    Run r;
                    r.e.setSize(k.size);
                    r.e.setKey(key, 0);
                    r.e.setVowel(base);
                    r.e.padDown(pad, 90);
                    r.go(2.6);
                    for (int h = 1; h * f0 < std::min(3300.0, want[2]); ++h) {
                        double p = 0;
                        for (double c = -40; c <= 40; c += 10) p += r.tone(h * f0 * std::exp2(c / 1200), 2.1, 2.5);
                        const int b = (int)(h * f0 / kBin);
                        sum[b] += 10 * std::log10(p + 1e-14) + 20 * std::log10(h * f0);
                        ++hits[b];
                    }
                }
            }
            double lo = want[0] * 0.6;
            for (int n = 0; n < 2; ++n) {
                const double hi = (want[n] + want[n + 1]) / 2;
                double best = -1e9, found = 0;
                for (int b = (int)(lo / kBin); b * kBin < hi && b < 60; ++b) {
                    /* A peak, not the slope of the one below; three bins
                     * together, as the notes do not fall evenly. */
                    const auto level = [&](int i) {
                        double t = 0;
                        int c = 0;
                        for (int j = std::max(0, i - 1); j <= std::min(59, i + 1); ++j) t += sum[j], c += hits[j];
                        return c > 1 ? t / c : -1e9;
                    };
                    if (n && level(b - 1) > level(b)) continue;
                    if (level(b) > best) best = level(b), found = (b + 0.5) * kBin;
                }
                INFO((k.size == 4 ? "men " : "women ") << kVowelName[v] << " F" << n + 1 << " want " << want[n] << " found " << found);
                CHECK(std::fabs(found - want[n]) <= std::max(75.0, 0.09 * want[n]));
                lo = hi;
            }
        }
    }
}

TEST_CASE("one pad or sixteen: about as loud, never past full scale")
{
    double quiet = 100, loud = -100;
    const std::vector<std::vector<int>> plays = {{4}, {9}, {15}, {0}, {3}, {0, 8}, {4, 6, 8, 11}, {0, 4, 6, 8, 11},
                                                 {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}};
    for (const auto& pads : plays) {
        Run r(44100, 0.45f);
        for (int p : pads) r.e.padDown(p, 127);
        r.go(3.0);
        const double l = dB(r.rms(0.8, 3.0));
        quiet = std::min(quiet, l);
        loud = std::max(loud, l);
        REQUIRE(r.peak() < 0.6f);
    }
    WARN("RMS " << quiet << " .. " << loud << " dBFS");
    REQUIRE(loud - quiet < 4.0);
    REQUIRE(quiet > -24.0);
    REQUIRE(loud < -15.0);
}

TEST_CASE("every vowel, note and choir at one level")
{
    double quiet = 100, loud = -100;
    for (int size = 0; size < kSizes; ++size)
        for (float v : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
            for (int pad : {0, 4, 15}) {
                Run r;
                r.e.setSize(size);
                r.e.setVowel(v);
                r.e.padDown(pad, 90);
                r.go(2.0);
                const double l = dB(r.rms(0.8, 2.0));
                quiet = std::min(quiet, l);
                loud = std::max(loud, l);
            }
    WARN("RMS " << quiet << " .. " << loud << " dBFS");
    REQUIRE(loud - quiet < 9.0);
}

TEST_CASE("the finger's side: that pad's vowel goes darker or brighter, back in the middle it is as it was, also at full pressure")
{
    for (int press : {0, 255}) {
        Run r;
        r.e.padDown(6, 90);
        r.e.padDown(8, 90);
        r.e.setPressure(6, (uint8_t)press);
        r.go(2.5);
        const auto vowel = [&](int g) { Mouth m; r.e.mouth(g, m); return m.vowel; };
        const float mid = vowel(6), other = vowel(8);
        r.e.setPan(6, -1);
        r.go(0.5);
        CHECK(vowel(6) < mid - 1.0f);
        r.e.setPan(6, 1);
        r.go(0.5);
        CHECK(vowel(6) > mid + 0.6f);
        r.e.setPan(6, 0);
        r.go(0.5);
        CHECK(std::fabs(vowel(6) - mid) < 0.05f);
        CHECK(std::fabs(vowel(8) - other) < 0.05f);
    }
}

TEST_CASE("nothing clicks: vowel, pressure, chord, key, choir, stolen singers, release")
{
    const auto check = [](const char* what, Run& r, double at) {
        const double before = r.edge(at - 0.4, at - 0.01), during = r.edge(at, at + 0.12), after = r.edge(at + 0.15, at + 0.5);
        INFO(what << ": " << dB(before) << " | " << dB(during) << " | " << dB(after) << " dB above 7 kHz");
        CHECK(during < 2.0 * std::max(before, after));
    };
    const auto start = [](Run& r) {
        r.e.padDown(0, 90);
        r.e.padDown(6, 90);
        r.go(1.5);
    };
    { Run r; start(r); r.e.setVowel(1); r.go(1); check("vowel up", r, 1.5); r.e.setVowel(0); r.go(1); check("vowel down", r, 2.5); }
    { Run r; start(r); r.e.setPressure(0, 255); r.e.setPressure(6, 255); r.go(1); check("pressure", r, 1.5); }
    { Run r; start(r); r.e.setPan(0, 1); r.e.setPan(6, -1); r.go(1); check("rolled to a side", r, 1.5); }
    { Run r; start(r); r.e.padDown(1, 90); r.go(1); check("chord", r, 1.5); r.e.padUp(1); r.go(1); check("chord back", r, 2.5); }
    { Run r; start(r); r.e.setKey(7, 1); r.go(1); check("key", r, 1.5); }
    { Run r; start(r); r.e.setSize(5); r.go(1); check("choir", r, 1.5); }
    { Run r; start(r); r.e.padUp(0); r.e.padUp(6); r.go(1); check("release", r, 1.5); }
    {
        Run r;
        start(r);
        for (int p = 4; p < 16; ++p) {
            if (p == 6) continue;
            const double t = (double)r.all.size() / 2 / r.rate;
            r.e.padDown(p, 90);
            r.go(0.6);
            check("one more note", r, t);
        }
    }
}

TEST_CASE("a minute of wild play: finite, in range, no DC")
{
    Run r(48000, 0.45f);
    unsigned d = 12345;
    const auto dice = [&](int n) { d = d * 1103515245u + 12345u; return (int)((d >> 16) % (unsigned)n); };
    for (int i = 0; i < 1200; ++i) {
        const int p = dice(16);
        switch (dice(10)) {
        case 0: r.e.setVowel((float)dice(101) / 100); break;
        case 1: if (dice(5) == 0) r.e.setSize(dice(kSizes)); break;
        case 2: r.e.setHall((float)dice(101) / 100); break;
        case 3: if (dice(5) == 0) r.e.setKey(dice(12), dice(kScales)); break;
        case 4: case 5: r.e.setPressure(p, (uint8_t)dice(256)); break;
        case 6: case 7: r.e.padUp(p); break;
        default: r.e.padDown(p, (uint8_t)(1 + dice(127))); break;
        }
        r.go(0.05, 1 + (uint32_t)dice(256));
    }
    double dc = 0;
    bool finite = true;
    for (float v : r.all) {
        finite &= std::isfinite(v);
        dc += v;
    }
    REQUIRE(finite);
    REQUIRE(r.peak() < 0.6f);
    REQUIRE(std::fabs(dc / (double)r.all.size()) < 0.001);
}

TEST_CASE("a finger: as strong on an edge as in the middle, a side only when it has one")
{
    // A pad's own numbers, one press getting harder on the right edge.
    const PadTouch edge = PadTouch::from(54, 63), mid = PadTouch::from(94, 53), firm = PadTouch::from(114, 14);
    CHECK(edge.lean > 0.8f);
    CHECK(mid.lean < edge.lean);
    CHECK(firm.lean == 0);
    CHECK(edge.force > 0.7f);
    CHECK(mid.force >= edge.force);
    CHECK(firm.force == 1);
    CHECK(PadTouch::from(54, -64).lean < -0.8f);
    CHECK(PadTouch::from(20, 0).lean == 0);
    CHECK(PadTouch::from(0, 0).force == 0);
    CHECK(PadTouch::from(127, 63).lean <= 1);
}
