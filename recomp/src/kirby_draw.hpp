// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Kirby drawn in other colours (kirby_draw.cpp).

#pragma once

#include <cstdint>
#include <vector>

#include "recomp.h"

#include "kirby_looks.hpp"
#include "native_mods.hpp"

namespace halberd::kirby_draw {

struct Rgb {
    float r, g, b;
};

// More players than player 1 (a mod's). Without it, or with it off, player
// 1's Kirby alone is drawn in its colours here; with it on, its code draws
// everyone's.
struct Party {
    bool (*on)() = nullptr;
    bool (*others)() = nullptr;  // more than one Kirby is in the level now
};
void set_party(const Party& party);

bool recoloured(int player);  // 0-3: in colours other than Kirby's own
Rgb hud_colour(int player);

// The model an object's slot is drawn with, in a player's colours: a Kirby's
// (`own`) or something it made, which is left as it is unless it has one of
// a Kirby's palettes. Its own colours if the player has no others.
void colour_slot(uint8_t* rdram, uint32_t slot, bool own, int player);
void own_model(uint8_t* rdram, uint32_t slot);  // the slot's own again
void slots_traded(uint32_t a, uint32_t b);      // two slots traded everything they have

// The copies made are of models that may have gone: made again as they are next drawn.
void models_gone(bool palettes_too = false);  // (palettes_too: the Kirbys' own were loaded again as well)

// `draw`, an object's draw, with what it draws of slot `slot`'s model in a
// player's colours (after colour_slot).
void draw_coloured(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot, int player);
// The object drawn once more, as a player's, its root moved by (dx, dy, dz).
void draw_copy(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot, int player,
               float dx, float dz, float dy = 0.0f);
// The object's own draw, of a Kirby that stands for player 1.
void draw_first(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, uint32_t slot);

// The game over screen's cast (one model), with these players' Kirbys drawn
// again at places on its stand; player 1's instead of the one that is there, in its place.
struct StandPlace {
    int player;
    float x, z;
};
bool is_game_over_cast(uint8_t* rdram, uint32_t gobj);
void draw_game_over(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj, const StandPlace* places, int count);

uint32_t cutscene_model(uint32_t slot);  // the model a cutscene's actor was given, 0 none
bool is_kirby_model(uint32_t model);     // one of Kirby's in the cutscenes

const std::vector<GameWrap>& wraps();  // what player 1's Kirby alone needs

void larger_frame_memory(uint8_t* rdram);  // after gtlResetHeap: more Kirbys are drawn than the game made room for

// The memory above the game's the copies are in (see kirby_draw.cpp).
constexpr uint32_t kModels = 0x80A40400, kModelBytes = 0x10000, kModelCopies = 11;
constexpr uint32_t kModelsEnd = kModels + kModelBytes * kModelCopies;  // (0x80AF0400)
constexpr uint32_t kPalettes = 0x80AF8000;

} // namespace halberd::kirby_draw
