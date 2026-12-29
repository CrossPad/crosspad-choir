#include <catch2/catch_test_macros.hpp>

#include "ChoirHarmony.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace choir;

namespace {
bool inScale(int key, int scale, int midi)
{
    const int d = ((midi - key) % 12 + 12) % 12;
    for (int s : kScaleDefs[scale].step) if (s == d) return true;
    return false;
}

/// The least the upper three could move without leaving their range, found the slow way.
int leastMove(const int prev[kParts], const int up[3], int bass, const Size& z)
{
    int best = 1000;
    for (int t = z.upLo; t <= z.upHi; ++t)
        for (int a = t + 1; a <= std::min<int>(z.upHi, t + 12); ++a)
            for (int s = a + 1; s <= std::min<int>(z.upHi, a + 12); ++s) {
                std::vector<int> have = {t % 12, a % 12, s % 12}, want = {up[0], up[1], up[2]};
                std::sort(have.begin(), have.end());
                std::sort(want.begin(), want.end());
                if (have != want || t <= bass) continue;
                best = std::min(best, std::abs(t - prev[1]) + std::abs(a - prev[2]) + std::abs(s - prev[3]));
            }
    return best;
}
} // namespace

TEST_CASE("every pad is in key, solo pads rise")
{
    for (int k = 0; k < 12; ++k)
        for (int s = 0; s < kScales; ++s) {
            for (int p = 4; p < 16; ++p) {
                REQUIRE(inScale(k, s, soloMidi(k, s, 3, p)));
                if (p > 4) REQUIRE(soloMidi(k, s, 3, p) > soloMidi(k, s, 3, p - 1));
            }
            for (int p = 0; p < 4; ++p) {
                int pc[3];
                chordTones(k, s, p, pc);
                for (int t : pc) REQUIRE(inScale(k, s, t));
            }
        }
}

TEST_CASE("the parts move as little as they can, stay near their range and never cross")
{
    unsigned dice = 7;
    int worstUpper = 0, worstBass = 0;
    for (const Size& z : kSizeDefs)
        for (int k = 0; k < 12; ++k)
            for (int s = 0; s < kScales; ++s) {
                int v[kParts] = {};
                for (int step = 0; step < 40; ++step) {
                    dice = dice * 1103515245u + 12345u;
                    const int pad = step < 8 ? step % 4 : (int)(dice >> 16) % 4;
                    int up[3], next[kParts];
                    chordTones(k, s, pad, up);
                    voiceLead(v, up, up[0], z, next);
                    INFO(z.name << " key " << k << " " << kScaleDefs[s].name << " step " << step);
                    REQUIRE(next[0] % 12 == up[0]);
                    REQUIRE((next[0] >= z.bassLo - 4 && next[0] <= z.bassHi + 4));
                    REQUIRE((next[1] >= z.upLo - 4 && next[3] <= z.upHi + 4));
                    REQUIRE((next[0] < next[1] && next[1] < next[2] && next[2] < next[3]));
                    if (v[0]) {
                        int sum = 0;
                        for (int i = 1; i < kParts; ++i) {
                            sum += std::abs(next[i] - v[i]);
                            worstUpper = std::max(worstUpper, std::abs(next[i] - v[i]));
                        }
                        REQUIRE(sum <= leastMove(v, up, next[0], z));
                        worstBass = std::max(worstBass, std::abs(next[0] - v[0]));
                    }
                    std::copy(next, next + kParts, v);
                }
            }
    WARN("largest step: upper parts " << worstUpper << ", bass " << worstBass << " semitones");
    REQUIRE(worstUpper <= 6);
    REQUIRE(worstBass <= 11);         // never a whole octave
}

TEST_CASE("chord names")
{
    char b[16];
    chordName(0, 0, 0, 0, b, sizeof b);
    REQUIRE(std::string(b) == "C");
    chordName(0, 0, 1, 1, b, sizeof b);
    REQUIRE(std::string(b) == "Am");
    chordName(0, 0, 2, 0, b, sizeof b);
    REQUIRE(std::string(b) == "F/C");
}
