// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the game in step with others' (online_sync.cpp).

#pragma once

#include <cstdint>

#include "online.hpp"
#include "recomp.h"

namespace halberd::online {

// Whether the game gets its input step by step, the same on every PC.
bool in_step();
// Of the step the game is in: a player's input, and who plays (a bit each).
StepInput step_input(int player);
uint32_t step_players();
// For what is to be by chance, but the same for everyone.
uint32_t step_chance();

// contSetPlayerPads: the game takes the controllers, once per update.
void around_pads(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
// gtlMain: a scene's updates and pictures, until it is over.
void around_scene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

} // namespace halberd::online
