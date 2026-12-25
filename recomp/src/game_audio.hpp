// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own sound: how loud its music and its sound effects are, and its
// Stereo / Mono setting; and its other one, the HUD's style (game_audio.cpp).

#pragma once

#include <cstdint>

#include "recomp.h"

namespace halberd::game_audio {

// From the menu, any thread. 0.0 to 1.0.
void set_levels(float music, float effects);
float music_level();

// Its Options > Sound, which each save file has: Unknown until the game runs.
enum class Sound { Unknown, Stereo, Mono };
Sound sound();
void set_sound(Sound to);  // (the game's thread does it, in its next update)
bool mono();

// Its Options > Display, 0 to 4, which each save file has too; -1 without one.
int hud_style();
void set_hud_style(int to);

// Each game update, and the game's own call (game_code.cpp).
void bind(recomp_func_t* effects_volume, recomp_func_t* file_checksum, recomp_func_t* write_file);
void frame(uint8_t* rdram, recomp_context* ctx);
void around_effects_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

}  // namespace halberd::game_audio
