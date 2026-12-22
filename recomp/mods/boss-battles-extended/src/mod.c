// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss Battles Extended, a mod HALBERD comes with.
//
// Boss Battles (func_800A34C8, game state 33) runs the rooms in a list, one
// after another: world, stage and area each, then -1 (D_800BE438). The first
// three stages have a boss in a room of their own too, between two of the
// story's cutscenes (which the story's own loop plays, not the mode): Waddle
// Doo in 1-1, Adeleine in 1-2 and King Dedede in 1-3. The options put each of
// them first in the list, as they come in the story, and shuffle the whole
// list for every run.
//
// The longer list runs over the table after it (D_800BE498), which only the
// Theater's "play all" reads: that is put back when the mode ends.
//
// A boss leaves a crystal, and in the mode it ends the fight by itself after
// a moment (func_801D447C_ovl8), but only for the six worlds' bosses (kinds
// 0-5). These three leave the stage's crystal shard (6-8), and the room would
// never end: theirs is taken for one of the others'.

#include "halberd_mod.h"

typedef struct {
    s32 world, stage, area;
} Boss;

extern s32 D_800BE438[];
extern u32 gGameState;
extern u32* omCurrentObj;  // its slot first
extern u8 D_800E7880[];    // by slot: what kind it is
u32 osGetCount(void);

#define WORDS 34  // of the list's, up to the game's variables after the table
#define MOST (WORDS / 3)
#define BOSS_BATTLES 33

static s32 before[WORDS];
static s32 changed;

HOOK("func_800A34C8") void on_run(void) {
    static const Boss kMore[] = {{0, 0, 3}, {0, 1, 5}, {0, 2, 8}};
    static const char* const kOptions[] = {"waddle_doo", "adeleine", "dedede"};
    Boss bosses[MOST + 3];
    s32 i, n = 0, own = 0;
    changed = 0;
    if (!halberd_mod_on()) return;
    for (i = 0; i < WORDS; i++) before[i] = D_800BE438[i];
    for (i = 0; i < 3; i++) {
        if (recomp_get_config_u32(kOptions[i])) bosses[n++] = kMore[i];
    }
    for (; own + 3 < WORDS && before[own] != -1; own += 3) {
        bosses[n].world = before[own];
        bosses[n].stage = before[own + 1];
        bosses[n++].area = before[own + 2];
    }
    if (3 * n >= WORDS) return;
    if (recomp_get_config_u32("random_order")) {
        u32 seed = osGetCount();
        for (i = n - 1; i > 0; i--) {
            s32 with;
            Boss swap;
            seed = seed * 1664525 + 1013904223;
            with = (s32)((seed >> 16) % (u32)(i + 1));
            swap = bosses[i];
            bosses[i] = bosses[with];
            bosses[with] = swap;
        }
    }
    for (i = 0; i < n; i++) {
        D_800BE438[3 * i] = bosses[i].world;
        D_800BE438[3 * i + 1] = bosses[i].stage;
        D_800BE438[3 * i + 2] = bosses[i].area;
    }
    D_800BE438[3 * n] = -1;
    changed = 1;
}
HOOK_RETURN("func_800A34C8") void after_run(void) {
    s32 i;
    if (!changed) return;
    for (i = 0; i < WORDS; i++) D_800BE438[i] = before[i];
    changed = 0;
}

// func_801D447C_ovl8: the crystal a boss leaves.
HOOK("func_801D447C_ovl8") void on_crystal(void) {
    u8* kind;
    if (omCurrentObj == 0 || gGameState != BOSS_BATTLES) return;
    kind = &D_800E7880[omCurrentObj[0]];
    if (*kind >= 6 && *kind <= 8) *kind = 0;
}
