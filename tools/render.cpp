// SPDX-License-Identifier: GPL-3.0-or-later
//
// Plays a score through the engine and writes a 16-bit WAV (or, with a name
// ending in .f32, raw stereo floats). Score lines: "<seconds> <verb> <args>":
//   down PAD VEL | up PAD | press PAD 0..255 | vowel 0..1 | size N | hall 0..1 | key K SCALE | end
#include "ChoirEngine.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 3) return std::fprintf(stderr, "render SCORE OUT [RATE]\n"), 2;
    const uint32_t rate = argc > 3 ? (uint32_t)std::atoi(argv[3]) : 44100;
    static choir::ChoirEngine e;
    e.onPrepare(64, rate);
    std::ifstream in(argv[1]);
    std::vector<float> all, b(128);
    std::string line;
    double busy = 0;
    const auto until = [&](double t) {
        const auto t0 = std::chrono::steady_clock::now();
        while ((double)all.size() / 2 / rate < t) {
            e.process(nullptr, b.data(), 64);
            all.insert(all.end(), b.begin(), b.end());
        }
        busy += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    while (std::getline(in, line)) {
        std::istringstream s(line);
        double t, a = 0, c = 0;
        std::string v;
        if (!(s >> t >> v)) continue;
        s >> a >> c;
        until(t);
        if (v == "down") e.padDown((int)a, (uint8_t)c);
        else if (v == "up") e.padUp((int)a);
        else if (v == "press") e.setPressure((int)a, (uint8_t)c);
        else if (v == "vowel") e.setVowel((float)a);
        else if (v == "size") e.setSize((int)a);
        else if (v == "hall") e.setHall((float)a);
        else if (v == "key") e.setKey((int)a, (int)c);
        else if (v == "end") break;
    }
    std::printf("%.1f s, %.2f %% of one core here\n", (double)all.size() / 2 / rate, 100 * busy * rate * 2 / (double)all.size());
    std::ofstream o(argv[2], std::ios::binary);
    if (std::string(argv[2]).find(".f32") != std::string::npos) {
        o.write((const char*)all.data(), (std::streamsize)(all.size() * 4));
        return 0;
    }
    std::vector<int16_t> pcm(all.size());
    for (size_t i = 0; i < all.size(); ++i) pcm[i] = (int16_t)(all[i] * 32767.0f);
    const uint32_t n = (uint32_t)pcm.size() * 2, riff = 36 + n, sixteen = 16, bytes = rate * 4;
    const uint16_t f[2] = {1, 2}, g[2] = {4, 16};
    o.write("RIFF", 4).write((const char*)&riff, 4).write("WAVEfmt ", 8).write((const char*)&sixteen, 4);
    o.write((const char*)f, 4).write((const char*)&rate, 4).write((const char*)&bytes, 4).write((const char*)g, 4);
    o.write("data", 4).write((const char*)&n, 4).write((const char*)pcm.data(), n);
}
