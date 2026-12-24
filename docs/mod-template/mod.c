// More Lives, a small HALBERD mod: game code that runs with the game's own.
// Functions and variables are named as in recomp/symbols.

#include "halberd_mod.h"

extern s32 gKirbyLives;  // one more than the HUD shows

// func_800A9AA8 loads a level's setup block (collision, paths, enemies).
HOOK("func_800A9AA8") void on_level_setup(u32 block, s32 kind) {
    const s32 lives = (s32)recomp_get_config_u32("lives") + 1;
    if (gKirbyLives < lives) gKirbyLives = lives;
}
