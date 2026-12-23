// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online with a game of one's own on each PC (visitors.cpp).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "recomp.h"

namespace halberd::visitors {

// ---- on the game's threads

void frame(uint8_t* rdram, recomp_context* ctx);  // each game update
void bind(recomp_func_t* rect_colour, recomp_func_t* spawn_rect);
bool here();                                      // someone else's Kirby is where this PC's are
void draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* kirby_draw);
// As the planet select and a planet's stages open: 1, chosen already.
int pick_world(uint8_t* rdram);
int pick_level(uint8_t* rdram);

// ---- the network's (online.cpp)

void take(int pc, const uint8_t* data, size_t size);         // from another PC
bool wanted(int pc, const uint8_t* data, size_t size);       // whether that PC has a use for this
void gone(int pc);
std::string where(int pc);                                   // "1-2", "" not in a level

} // namespace halberd::visitors
