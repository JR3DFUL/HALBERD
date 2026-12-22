// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Boss Battles Extended, a mod HALBERD comes with
// (recomp/mods/boss-battles-extended).
//
// Boss Battles (func_800A34C8, game state 33) runs the rooms in a list, one
// after another: world, stage and area each, then -1 (D_800BE438). The first
// three stages have a boss in a room of their own too, between two of the
// story's cutscenes (which the story's own loop plays, not the mode): Waddle
// Doo in 1-1, Adeleine in 1-2 and King Dedede in 1-3. While the mod is on they
// come first in the list, as they do in the story.
//
// The longer list runs over the table after it (D_800BE498), which only the
// Theater's "play all" reads: that is put back when the mode ends.
//
// A boss leaves a crystal, and in the mode it ends the fight by itself after
// a moment (func_801D447C_ovl8), but only for the six worlds' bosses (kinds 0-5). These
// three leave the stage's crystal shard (6-8), and the room would never end: theirs is
// taken for one of the others'.

#include <cstdint>
#include <cstdio>
#include <iterator>

#include "halberd.hpp"
#include "settings.hpp"

namespace {

constexpr uint32_t kList = 0x800BE438;         // D_800BE438
constexpr uint32_t kGameState = 0x800BE4F0;    // gGameState
constexpr uint32_t kBossBattles = 33;
constexpr uint32_t kResult = 0x800D6B6C, kWon = 2, kPerfect = 3;  // D_800D6B6C
constexpr uint32_t kCurrentObject = 0x8004A7C4;  // omCurrentObj; its slot in +0
constexpr uint32_t kSort = 0x800E7880;         // D_800E7880: a byte a slot
constexpr uint32_t kShardFirst = 6, kShardLast = 8;
constexpr uint32_t kMore[] = {0, 0, 3, 0, 1, 5, 0, 2, 8};
constexpr uint32_t kMost = 34;                 // words up to the game's variables after the table

inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint8_t& byte_at(uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}

} // namespace

// func_800A34C8: the Boss Battles, from the first boss to the last.
void halberd::boss_battles_around_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    uint32_t before[kMost];
    for (uint32_t k = 0; k < kMost; k++) before[k] = word(rdram, kList + 4 * k);
    constexpr uint32_t more = static_cast<uint32_t>(std::size(kMore));
    uint32_t own = 0;  // words, the end's -1 left out
    while (own < kMost && before[own] != 0xFFFFFFFF) own++;
    const bool longer = settings().boss_battles_extended && own + more < kMost;
    if (longer) {
        for (uint32_t k = 0; k < more; k++) word(rdram, kList + 4 * k) = kMore[k];
        for (uint32_t k = 0; k <= own; k++) word(rdram, kList + 4 * (more + k)) = before[k];
        fprintf(stdout, "[halberd] Boss Battles Extended: %u bosses\n", (own + more) / 3);
        fflush(stdout);
    }
    original(rdram, ctx);
    if (settings().coop && word(rdram, kResult) == kPerfect && !coop_battles_perfect()) word(rdram, kResult) = kWon;
    if (longer) {
        for (uint32_t k = 0; k < kMost; k++) word(rdram, kList + 4 * k) = before[k];
    }
}

// func_801D447C_ovl8: the crystal a boss leaves, in the Boss Battles.
void halberd::boss_battles_around_crystal(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original) {
    const uint32_t object = word(rdram, kCurrentObject);
    if (object != 0 && word(rdram, kGameState) == kBossBattles) {
        uint8_t& sort = byte_at(rdram, kSort + word(rdram, object));
        if (sort >= kShardFirst && sort <= kShardLast) sort = 0;
    }
    original(rdram, ctx);
}
