// A HALBERD mod: game code that runs with the game's own. Functions are named
// as in recomp/symbols/kirby.us.syms.toml.

typedef unsigned int u32;
typedef int s32;

#define IN_SECTION(name) __attribute__((section(name), noinline, used))
#define HOOK(func)        IN_SECTION(".recomp_hook." func)         // runs before a game function
#define HOOK_RETURN(func) IN_SECTION(".recomp_hook_return." func)  // runs after it
#define REPLACE           IN_SECTION(".recomp_patch")              // instead of the game's function of that name

extern s32 gKirbyLives;  // the game's variables: kirby.us.data.syms.toml

// func_800A9AA8 loads a level's setup block (collision, paths, enemies).
HOOK("func_800A9AA8") void on_level_setup(u32 block, s32 kind) {
    (void)block;
    (void)kind;
    if (gKirbyLives < 6) {
        gKirbyLives = 6;  // start every level with 5 lives to spare
    }
}
