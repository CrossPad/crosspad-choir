# Choir

A small choir that sings under your fingers. The one app of the **choir** kit;
a prototype for the PC simulator. Everything is synthesised, no samples.

1. **Hold a pad**: voices sing it. The bottom row is four chords, the twelve above are solo notes, all in key.
2. **Press harder**: the mouth opens, u - o - a - e - i. No pressure at hand? **Turn the knob while a pad is held.**
   Press on the pad's left or right: a darker or a brighter vowel.
3. **Go from chord to chord** and the parts walk to the nearest notes. Hold one chord pad and add another: the bass stays on the first.
4. **Hit fast** and hard: ba, da, ba, da. Medium and fast: ma. Softly: a hum that opens.
5. **Turn the knob** with no pad held: the setting; push = the next one (VOWEL, SIZE, HALL, KEY); hold it = the next scale. A finger drawn across the screen is the vowel too.

The pads of the held chord's notes glow brighter: those fit. The first hits of
a mouse or a keyboard always count as medium, fast ones as hard.

## How it sounds

Up to 24 singers: a band-limited glottal pulse and breath through five
parallel formant filters (tables for a low and a high voice in
`src/ChoirTables.hpp`), each with its own tuning, throat, reaction time, late
vibrato and unsteadiness. A singer is never cut, only sent to another note.
They run at half the output rate; the hall is an eight-line feedback network.
On an ESP32-S3 with all 24 singing: ~820 instructions a frame (counted in
QEMU). Measured on a rev 2.1 board: 8 % of one core silent, 31 % a chord, 56 % with all 24
singers (without the mixer around it). 32 kB of internal RAM while open, the 51 kB hall in PSRAM.

## Build and test

```
cmake -S tests -B tests/build -DCROSSPAD_CORE_DIR=<crosspad-core> && cmake --build tests/build && ctest --test-dir tests/build
tests/build/choir_render tools/demo.score demo.wav
```

## Missing

Nothing is saved between starts, no recording, no MIDI out, no live view on a
computer. Consonants are b, d and m only. The vowel tables, the levels and the
hall were set by measurement, not by ear.

GPL-3.0-or-later.

## Changelog

- **0.3.0**: left/right on a pad, the knob with pads held, quieter
- **0.1.0**: first version
