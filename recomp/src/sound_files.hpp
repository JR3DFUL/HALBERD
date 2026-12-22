// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's sounds and songs, as they are in the ROM, and the files that
// Dump Assets makes of them and packs have for them (sound_files.cpp).

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace halberd::sounds {

// The sounds are recordings in two banks, each a table (loaded whole, at the
// start) and the recordings after it: the sound effects, and the instruments
// the songs are played with.
struct Bank {
    const char* folder;
    uint32_t table, table_end, data;  // in the ROM
    uint32_t pointer;                 // where the game keeps the loaded bank's address
};
constexpr Bank kBanks[2] = {
    {"Effects", 0x3E1400, 0x3E6BC0, 0x3E6BC0, 0x80096468},
    {"Instruments", 0x2A8CB0, 0x2B1510, 0x2B1510, 0x80096470},
};

struct Loop {
    uint32_t start = 0, end = 0, count = 0;  // count: 0 there is none, ~0 for ever
};
// A recording. The numbers are places in its bank's table.
struct Wave {
    uint32_t at = 0;                // its ALWaveTable
    uint32_t base = 0, length = 0;  // in the bank's data
    uint32_t loop_at = 0, book_at = 0;
    Loop loop;
};
constexpr int kRate = 32000;
constexpr uint32_t kBookBytes = 8 + 2 * 4 * 8 * 2;  // two samples back, four sets
constexpr uint32_t kLoopBytes = 12 + 32;

std::vector<Wave> waves(std::span<const uint8_t> rom, const Bank& bank);
std::vector<int16_t> decode(std::span<const uint8_t> rom, const Bank& bank, const Wave& wave);

// As the console plays it: 16 samples in nine bytes.
struct Encoded {
    std::vector<uint8_t> data;
    std::vector<uint8_t> book, loop;  // as in a table; no loop: empty
};
Encoded encode(std::vector<int16_t> samples, const Loop& loop);

std::vector<uint8_t> wav(const std::vector<int16_t>& samples, const Loop& loop);
// One channel at kRate. `loop` stays as it is if the file has none.
bool read_wav(std::span<const uint8_t> file, std::vector<int16_t>& samples, Loop& loop);

// The songs (ALCSeq): numbered from 1 as the game's rooms have them. In the
// ROM they are in another order (`place`, from 0; ~0: none).
constexpr uint32_t kSongTable = 0x250320, kSongs = 63;
uint32_t place(std::span<const uint8_t> rom, uint32_t number);
uint32_t number_at(std::span<const uint8_t> rom, uint32_t place);
extern const char* const kSongNames[kSongs];
std::span<const uint8_t> song(std::span<const uint8_t> rom, uint32_t number);
bool song_loops(std::span<const uint8_t> song);
std::vector<uint8_t> to_midi(std::span<const uint8_t> song);
// Empty, and why, if it is not one.
std::vector<uint8_t> from_midi(std::span<const uint8_t> midi, std::string& why);

}  // namespace halberd::sounds
