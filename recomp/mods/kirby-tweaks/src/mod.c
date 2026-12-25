// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Kirby Tweaks, a mod HALBERD comes with: Kirby's speed, running without the
// double tap, and the most health he can have. In co-op, every Kirby's (each is the game's Kirby in its turn).

#include "halberd_mod.h"

extern u32 gGameState;
extern u32* omCurrentObj;  // its slot first

// ---------------------------------------------------------------- speed
//
// func_800B531C, Kirby's movement tick, stores this frame's speed along the
// path (his own plus any push) in D_800E64D0, by slot, and the track code
// (func_800F8E6C, func_800F8C70) moves him by it; the tick puts his own speed
// back after them. So scaling it as the track code starts changes how far he
// moves each frame and nothing else (acceleration, top speed and animations
// keep theirs). A bump's speed, added last, is left as it is.
//
// Not in the title's demos (game states 4, 6 and 8: recorded buttons, which
// a faster Kirby runs into enemies with) nor in the moves the game makes for
// Kirby (actions 0x46-0x55, plydemo.c: doors, the warp star, getting on a
// ride, King Dedede's launch): their last step is the exact distance left,
// and a faster Kirby walks past the spot.

extern f32 D_800E64D0[];
extern u32 gEntityFuncListIDArray[];  // by slot, the action
extern u8 gKirbyState[];
#define HELD (*(u8*)(gKirbyState + 0x18))        // held in place: no speed
#define ON_PLATFORM (*(u16*)(gKirbyState + 0x160))
#define BUMP (*(f32*)(gKirbyState + 0x164))
extern s32 D_800D6B54;      // the tick leaves the speed alone

static s32 ticking;
HOOK("func_800B531C") void on_tick(void) { ticking = 1; }
HOOK_RETURN("func_800B531C") void after_tick(void) { ticking = 0; }
HOOK("func_800F8E6C") void on_track(void) {
    u32 slot, action;
    f32 speed, bump;
    if (!ticking) return;
    ticking = 0;
    if (!halberd_mod_on() || HELD != 0 || D_800D6B54 != 0) return;
    if (gGameState == 4 || gGameState == 6 || gGameState == 8) return;
    slot = omCurrentObj[0];
    action = gEntityFuncListIDArray[slot];
    if (action >= 0x46 && action <= 0x55) return;
    speed = (f32)recomp_get_config_double("speed");
    if (!(speed > 1.0f && speed <= 3.0f)) return;
    bump = ON_PLATFORM == 0 ? BUMP : 0.0f;
    D_800E64D0[slot] = (D_800E64D0[slot] - bump) * speed + bump;
}

// ---------------------------------------------------------------- run
//
// Kirby runs when a direction is pressed again within 6 frames of being let
// go. func_8016D81C, his walk, counts them in D_800E9720, by slot (0: not let
// go yet), and starts the run by itself; with Always Run it is always the
// first. Run Button does the same while Z, which the levels do not use, is
// held; with both, Z is for walking.
//
// The game's run only ends when he stops. One that started here also ends when
// it is no longer wanted: func_8016DD0C, his run, then goes back to the walk as
// a landing does. A double tap's own run stays one, whatever the button does,
// until the button has been used in it.

#define Z_BUTTON 0x2000
#define LEFT_RIGHT 0x0300
#define ACTION (*(u8*)(gKirbyState + 5))
#define RUNNING (*(u8*)(gKirbyState + 7))        // his speed, on the ground and in the air
#define TURNING (*(u32*)(gKirbyState + 0x34))
#define WALK 3
#define RUN 4

extern u16 gKirbyController[];  // [0]: the buttons held
extern u32 D_800E9720[];
void set_kirby_action_1(s32 change, s32 action);

static u8 ours[112];  // by slot: this mod's run

static s32 wanted(void) {
    s32 run;
    if (!halberd_mod_on() || gGameState == 4 || gGameState == 6 || gGameState == 8) return 0;  // (the demos)
    run = recomp_get_config_u32("always_run") != 0;
    if (recomp_get_config_u32("run_button") != 0 && (gKirbyController[0] & Z_BUTTON) != 0) run = !run;
    return run;
}

HOOK("func_8016D81C_ovl3") void on_walk(void) {
    const u32 slot = omCurrentObj[0];
    ours[slot] = wanted();
    if (ours[slot]) D_800E9720[slot] = 1;
}

HOOK_RETURN("func_8016DD0C_ovl3") void after_run(void) {
    const u32 slot = omCurrentObj[0];
    if (wanted()) ours[slot] = 1;
    else if (ours[slot] && ACTION == RUN && (TURNING & 1) == 0 && (gKirbyController[0] & LEFT_RIGHT) != 0) {
        ours[slot] = 0;
        RUNNING = 0;
        set_kirby_action_1(1, WALK);
    }
}

// ---------------------------------------------------------------- health
//
// The game stops Kirby's health at 6 itself; this stops it lower, in the
// levels the player plays.

extern f32 gKirbyHp;
extern f32 D_800E7B20[];  // by slot: an object's health, Kirby's in his
extern s32 D_800D6E8C;    // what the HUD heads for

#define BOSS_BATTLES 33

static s32 most = 6;   // the option
static s32 told = 6;   // what HALBERD was told
static s32 playing;    // a level's run

static void cap(void) {
    if (!playing || !(gKirbyHp > (f32)most)) return;
    gKirbyHp = (f32)most;
    D_800E7B20[0] = (f32)most;
    D_800D6E8C = most;
}

// Once per game update.
HOOK("func_80000510") void on_update(void) {
    most = halberd_mod_on() ? (s32)recomp_get_config_u32("max_health") : 6;
    if (most < 1 || most > 6) most = 6;
    if (most == told) return;
    halberd_set_full_health(most);
    told = most;
}
// A level's run: mode 0 the game's, 1 a demo; the Boss Battles'.
HOOK("func_800F6AD4") void on_level(s32 mode) {
    playing = mode == 0 || gGameState == BOSS_BATTLES;
    cap();
}
HOOK_RETURN("func_800F6AD4") void after_level(void) { playing = 0; }
HOOK("func_800F61A0") void on_level_frame(void) { cap(); }
HOOK_RETURN("change_kirby_hp") void after_change(void) { cap(); }
