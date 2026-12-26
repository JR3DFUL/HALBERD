// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For HALBERD mods with code, in C: a mod is game code, which HALBERD runs
// with the game's own. mod-api/build.sh builds one; recomp/mods has examples.
//
// The game's functions and variables are used by the names in
// recomp/symbols (declare a variable extern, a function as usual).

#ifndef HALBERD_MOD_H
#define HALBERD_MOD_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef float f32;

#define HALBERD_SECTION(name) __attribute__((section(name), noinline, used))
#define HOOK(func) HALBERD_SECTION(".recomp_hook." func)                // runs before a game function, with its arguments
#define HOOK_RETURN(func) HALBERD_SECTION(".recomp_hook_return." func)  // runs after it
#define REPLACE HALBERD_SECTION(".recomp_patch")                        // instead of the game's function of that name
#define IMPORT(ret, name, args)                                                                       \
    _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wreturn-type\"")             \
        _Pragma("clang diagnostic ignored \"-Wunused-parameter\"")                                    \
            __attribute__((noinline, weak, section(".recomp_import.*"))) ret name args {}            \
    _Pragma("clang diagnostic pop")

#define ABS(a) ((a) < 0 ? -(a) : (a))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

// ---- N64ModernRuntime's. The mod's options (mod.toml), as they are now:
// a Bool's 0 or 1, an Enum's number, a Number's whole part.
IMPORT(u32, recomp_get_config_u32, (const char* option))
IMPORT(double, recomp_get_config_double, (const char* option))
// In a HOOK_RETURN: what the function returned.
IMPORT(s32, recomphook_get_return_s32, (void))
IMPORT(void*, recomphook_get_return_ptr, (void))

// ---- HALBERD's.
// Whether the mod is on. The mods HALBERD comes with are loaded either way,
// so that they can be switched while the game runs.
IMPORT(s32, halberd_mod_on, (void))
// A number by chance: the same on every PC in Online, so for all chance.
IMPORT(u32, halberd_random, (void))
// How much wider than 4:3 the picture is (1 at 4:3).
IMPORT(f32, halberd_widescreen_factor, (void))
// How many of the picture's lines (10 to 230) are not seen at the top, and as
// many at the bottom: some with Remove Black Border.
IMPORT(f32, halberd_picture_cut, (void))
// How many of the picture's lines each of the game's is drawn with (1 at the
// original resolution).
IMPORT(f32, halberd_picture_scale, (void))
// Co-op's HUD with a part for each player (HUD Layout: Side by Side): its
// columns, 0 while there is none, and its picture (RGBA5551, 48 rows of 1024).
IMPORT(u32, halberd_hud_width, (void))
IMPORT(u16*, halberd_hud_picture, (void))
// The most health a Kirby has, for co-op's revivals and sharing (6).
IMPORT(void, halberd_set_full_health, (s32 health))

// An Enum option's pick, by its place in the list (online each player's Kirby
// color is their own).
IMPORT(u32, halberd_option_pick, (const char* option))
// The options of an option with options_from (a text file in the mod's
// folder, "Name = ..." a line): what the picked one's line has after the
// name; 0 if it is one of the option's own.
IMPORT(s32, halberd_option_line, (const char* option, char* out, s32 size))
// That made no sense: the menu says so.
IMPORT(void, halberd_option_unread, (const char* option))

// A Kirby's colors.
typedef struct {
    u16 body[16];     // the body's palette, RGBA5551
    u32 arms, feet;   // 0xRRGGBB00
    u32 whole_eyes;   // the whole eyes of its faces in color 13, their light in 4, their edge in 7
} KirbyLook;
// The game's own four, 0 pink to 3 blue; 0 while they are not read yet.
IMPORT(s32, halberd_game_kirby, (s32 color, KirbyLook* out))
// What player 0-3's Kirby is drawn in (co-op's 1-3); 0: its own again.
IMPORT(void, halberd_set_kirby, (s32 player, const KirbyLook* look))

#endif
