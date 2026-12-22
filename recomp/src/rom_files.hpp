// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's files, as they are in a ROM: eight banks, each with four kinds
// and a table of where each file is (struct BankHeader, D_800D0184 in ovl1).

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace halberd::rom_files {

constexpr uint32_t kBanks = 8;
constexpr uint32_t kUsaTableRom = 0x783D4;  // D_800D0184 in the ROM
constexpr uint32_t kTable = 0x800D0184;

enum Kind { kModels, kPictures, kAnimations, kOthers, kKinds };
struct Range {
    uint32_t from = 0, to = 0;  // in its ROM
};

inline bool good(Range r, size_t size) {
    return r.from < r.to && r.to <= size && r.to - r.from < 0x100000;
}

inline uint32_t be32(std::span<const uint8_t> d, size_t at) {
    return at + 4 <= d.size() ? uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | d[at + 3] : 0;
}

// A ROM's file tables.
struct Tables {
    uint32_t base = 0;                 // an address less its place in the ROM
    uint32_t header[kBanks] = {};      // the banks' headers
    uint32_t words[kBanks][8] = {};

    bool read(std::span<const uint8_t> rom, uint32_t at, uint32_t address) {
        base = address - at;
        for (uint32_t b = 0; b < kBanks; b++) {
            header[b] = be32(rom, at + 4 * b);
            if (header[b] - base >= rom.size()) return false;
            for (uint32_t k = 0; k < 8; k++) words[b][k] = be32(rom, header[b] - base + 4 * k);
        }
        return true;
    }
    uint32_t table(uint32_t bank, Kind kind) const { return words[bank][kind * 2]; }
    uint32_t data(uint32_t bank, Kind kind) const { return words[bank][kind * 2 + 1]; }
    // How many entries its table has (pictures and animations: one more than files).
    uint32_t entries(uint32_t bank, Kind kind) const {
        return ((kind == kOthers ? header[bank] : table(bank, Kind(kind + 1))) - table(bank, kind)) / 4;
    }
    uint32_t count(uint32_t bank, Kind kind) const {
        const uint32_t n = entries(bank, kind);
        return kind == kModels ? n / 2 : n > 0 ? n - 1 : 0;
    }
    Range file(std::span<const uint8_t> rom, uint32_t bank, Kind kind, uint32_t number) const {
        const uint32_t at = table(bank, kind) - base;
        if (kind == kModels) return {be32(rom, at + 8 * number), be32(rom, at + 8 * number + 4)};
        return {be32(rom, at + 4 * number) + data(bank, kind), be32(rom, at + 4 * number + 4) + data(bank, kind)};
    }
};

}  // namespace halberd::rom_files
