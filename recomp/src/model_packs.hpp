// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Models in asset packs (model_packs.cpp).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "sound_packs.hpp"

namespace halberd::model_packs {

// How many of a pack's files are models.
size_t count(const std::vector<std::string>& files);
// The packs that are on, the last one wins (asset_packs.cpp).
void load(const std::vector<sound_packs::Source>& packs);
std::string problem(const std::string& pack);
bool any(const std::string& pack);  // a pack that is on: some of its models are used

// Room for them after the game's ROM, `at` is where it starts.
constexpr uint32_t kRoom = 0x800000;
void boot(uint32_t at);
// Each game update (game_code.cpp).
void frame(uint8_t* rdram);

}  // namespace halberd::model_packs
