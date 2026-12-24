// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online with a game of one's own on each PC (visitors.cpp).

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "recomp.h"

namespace halberd::visitors {

// ---- on the game's threads

void frame(uint8_t* rdram, recomp_context* ctx);  // each game update
void still_here();  // while the menu holds the game (menu_pauses_game)
void bind(recomp_func_t* rect_colour, recomp_func_t* spawn_rect, recomp_func_t* save_file);
bool here();                                      // someone else's Kirby is where this PC's are
void draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* kirby_draw);

// What a PC says of a Kirby, with its pose (co-op's others.inc knows what it means).
using Info = std::array<uint32_t, 5>;
// Another PC's Kirby in this PC's room.
struct Other {
    int pc = 0, pad = 0;
    float pos[3] = {};
    float angle = 0.0f;  // its model's turn
    Info info{};
};
std::vector<Other> others();
bool in_my_room(int pc);
bool goes_there(int pc);       // it is in the room this PC's game is going into, or in
bool comes_along(int pc);      // it is elsewhere, and will be brought to where this one is (the bounds: one room, or one stage as it begins)
int room_owner();  // the first PC of those in this one's room (this one, alone)
// A run of Boss Battles begins, and asks for its chance number: that of who is in
// one already, so that all have the same bosses in the same order.
uint32_t battle_luck();
void in_form(int pc, int pad, bool on);                     // an object stands for it (co-op's shows.inc)
int player_of(int pc, int pad);                             // whose colors those are (kirby_draw.hpp), -1: none now
void hide(int pc, int pad, bool hidden);                    // not drawn
void place_at(int pc, int pad, const float* pos);           // drawn there, not where it says (nullptr: where it says)
using InfoOf = Info(uint8_t* rdram, uint32_t slot, int player);
void set_info(InfoOf* info, void (*before_draw)(uint8_t* rdram));  // (before_draw: the others are drawn next)

// Messages among the PCs, for the game's code. post(): to those in this one's
// room, may be lost. tell(): to everyone, arrives, and in order.
struct Message {
    int from = 0;
    bool here = false;  // sent from the room this PC is in now
    int world = 0, level = 0;  // sent from there
    std::vector<uint8_t> data;
};
void post(const std::vector<uint8_t>& data);
void tell(const std::vector<uint8_t>& data);
bool hear(Message& message);
void tell_change(const std::string& line);  // the host's change to a mod or a cheat (add_ons.cpp)

// As the planet select and a planet's stages open: 1, chosen already.
int pick_world(uint8_t* rdram);
int pick_level(uint8_t* rdram);

// ---- the network's (online.cpp)

void take(int pc, const uint8_t* data, size_t size);         // from another PC
bool wanted(int pc, const uint8_t* data, size_t size);       // whether that PC has a use for this
void gone(int pc);
std::string where(int pc);                                   // "1-2", "" not in a level

} // namespace halberd::visitors
