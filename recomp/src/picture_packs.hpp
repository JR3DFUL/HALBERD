// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Whole pictures in asset packs (picture_packs.cpp).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace RT64 {
struct Application;
struct ReplacementMap;
}

namespace halberd::pictures {

// While RT64's packs are loaded (its map locked): none of the ones before is
// left, then for each pack its files. Returns how many pictures it has.
void clear();
uint32_t add_pack(RT64::ReplacementMap& map, uint32_t index, const std::vector<std::string>& files);

// Before RT64 reads a task: notes the pieces its lists draw of such pictures.
void find_pieces(RT64::Application* app, uint8_t* rdram, uint32_t list, uint32_t ucode_data);
// Which picture is at `address`, if a pack has another for it: s2dex_bg_copy.cpp
// cuts those itself. As of find_pictures().
constexpr uint32_t kNone = ~0u;
uint32_t replaced(uint32_t address);
void find_pictures(const uint8_t* rdram);
// The game reads from its ROM (game_code.cpp).
void read_from_rom(uint32_t rom, uint32_t address, uint32_t size);

}  // namespace halberd::pictures
