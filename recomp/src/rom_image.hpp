// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The player's ROMs: reading one (rom_image.cpp) and what HALBERD keeps them as
// in its data folder. The Windows installer uses this too.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace halberd {

inline constexpr const char* kExpectedRomSha1 = "6cea2d46b929a3bb347b060a77fccc83526fb855";
inline constexpr const char* kUsaRomFile = "kirby64.n64.us.1.0.z64";  // (kGameId, as librecomp names it)
inline constexpr const char* kJapaneseRomFile = "kirby64.jp.z64";

struct RomImage {
    std::vector<uint8_t> bytes;   // in .z64 order
    const char* order = nullptr;  // the order it was in; nullptr: that is no N64 ROM
    bool read = false, zipped = false;
    std::string entry;            // its name in the .zip
};
RomImage read_rom_image(const std::filesystem::path& path);
bool is_usa_rom(const std::vector<uint8_t>& rom);       // the one HALBERD plays
bool is_japanese_rom(const std::vector<uint8_t>& rom);

std::string sha1_hex(const uint8_t* data, size_t size);  // (sha1.cpp)

}  // namespace halberd
