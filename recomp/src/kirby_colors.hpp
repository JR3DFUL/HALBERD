// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: each player's Kirby colours (kirby_colors.cpp).

#pragma once

#include <array>
#include <cstdint>

namespace halberd {

constexpr int kKirbyPlayers = 4;
constexpr int kKirbyColorCount = 53;  // the options of kirby-colors/mod.json, Default (0) first

struct KirbyLook {
    std::array<uint16_t, 16> body{};    // the body's palette, RGBA5551
    uint32_t arms = 0, feet = 0;        // 0xRRGGBB00
    bool operator==(const KirbyLook&) const = default;
};

// 0 until the game's own colours are read; changes when a player's do.
uint32_t kirby_colors_generation();
const KirbyLook& kirby_look(int player);  // 0-3
const KirbyLook& kirby_own_look();        // pink

} // namespace halberd
