// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Music and sounds in asset packs (sound_packs.cpp).

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "recomp.h"

namespace halberd::sound_packs {

struct Source {
    std::string name;
    std::filesystem::path path;
    std::vector<std::string> files;
};

// How many of a pack's files are music or sounds.
size_t count(const std::vector<std::string>& files);
// The packs that are on, the last one wins (asset_packs.cpp; the reading is
// a thread's of its own).
void load(std::vector<Source> packs);
std::string problem(const std::string& pack);

// Room for them after the game's ROM, `at` is where it starts.
constexpr uint32_t kRoom = 0x800000;
void boot(uint32_t at);

// Each game update, and the game's own calls (game_code.cpp).
void bind(recomp_func_t* set_volume);
void frame(uint8_t* rdram, recomp_context* ctx);
void around_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
void around_stop(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
void around_play(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

// The song stands still, and goes on (Co-Op, for a Kirby that is down).
void hold(bool on);

// The SDL callback: a pack's song into `out`, over the game's sound.
void mix(float* out, int frames);

}  // namespace halberd::sound_packs
