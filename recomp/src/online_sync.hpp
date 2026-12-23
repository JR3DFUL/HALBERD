// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the game in step with others' (online_sync.cpp).

#pragma once

#include <array>
#include <cstdint>

#include "recomp.h"

namespace halberd::online {

struct StepInput {
    uint16_t buttons = 0;
    int8_t x = 0, y = 0;  // the stick, -127 to 127
};
using StepInputs = std::array<StepInput, 4>;

// Whether the game gets its input step by step, the same on every PC.
bool in_step();
// Of the step the game is in: a player's input, and who plays (a bit each).
StepInput step_input(int player);
uint32_t step_players();

// contSetPlayerPads: the game takes the controllers, once per update.
void around_pads(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

} // namespace halberd::online
