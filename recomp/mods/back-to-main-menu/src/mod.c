// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Back to Main Menu, a mod HALBERD comes with: B leaves the planet select as A
// does, but for the file select.

#include "halberd_mod.h"

extern u32* omCurrentObj;         // its slot first
extern u32 gPlayerControllers[];  // [0]: held and pressed buttons, the stick
extern u32 D_800E9AA0[], D_800E9C60[];  // by slot: its first frames, a move
extern u32 D_8015C710_ovl4;       // picked
extern u32 D_800D6B78;            // where to, which the game's loop asks for after it: 1 back
void play_sound(s32 id);

#define B_BUTTON 0x4000
#define SOUND_BACK 0x276  // the stage select's for B

// func_80158428_ovl4: the planet select's buttons, once a frame while it
// waits for one. It sees none in the frame B is pressed (not in a move, nor
// in its first frames).
static u32 leaving, pad[3];
HOOK("func_80158428_ovl4") void on_buttons(void) {
    u32 slot, i;
    leaving = 0;
    if (!halberd_mod_on() || omCurrentObj == 0) return;
    slot = omCurrentObj[0];
    if ((gPlayerControllers[0] & B_BUTTON) == 0 || D_800E9AA0[slot] != 0 || D_800E9C60[slot] != 0) return;
    leaving = 1;
    for (i = 0; i < 3; i++) {
        pad[i] = gPlayerControllers[i];
        gPlayerControllers[i] = 0;
    }
}
HOOK_RETURN("func_80158428_ovl4") void after_buttons(void) {
    u32 i;
    if (!leaving) return;
    leaving = 0;
    for (i = 0; i < 3; i++) gPlayerControllers[i] = pad[i];
    D_8015C710_ovl4 = 1;
    D_800D6B78 = 1;
    play_sound(SOUND_BACK);
}
