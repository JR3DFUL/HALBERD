# Patches

This page covers how a mod with code hooks, replaces and calls functions of the game, and how two mods work together.

All examples need this line at the top of `mod.c`:

```c
#include "halberd_mod.h"
```

## Hooks and replacements

A hook is a function of your mod that runs before or after a function of the game.

| Macro | Effect |
| --- | --- |
| `HOOK("name")` | Runs your function before the game's function, with the same arguments. |
| `HOOK_RETURN("name")` | Runs your function after the game's function. |
| `REPLACE` | Runs your function in place of the game's function with the same name. |

```c
extern s32 gKirbyLives;

HOOK("func_800A9AA8") void on_level_setup(u32 block, s32 kind) {
    if (gKirbyLives < 21) gKirbyLives = 21;
}
```

```c
extern f32 gKirbyHp;

REPLACE void change_kirby_stars(s32 count) {
    gKirbyHp = 6.0f;
}
```

Several mods can hook the same function. Only one mod can replace a function, so use a hook if it is enough.

A `HOOK_RETURN` function has no arguments. [API](api.md#return-values) lists the functions that read what the game's
function returned.

## Use functions and variables of the game

Declare them with the names in `recomp/symbols`:

```c
extern s32 gKirbyLives;
void play_sound(u32 id);
```

| File | Contents |
| --- | --- |
| [`kirby.us.syms.toml`](../../recomp/symbols/kirby.us.syms.toml) | Functions, with address and size |
| [`kirby.us.data.syms.toml`](../../recomp/symbols/kirby.us.data.syms.toml) | Variables, with address |

The files do not contain types or arguments. Many names are only an address, such as `func_800A9AA8` or `D_800BE500`.
[API](api.md#functions-of-the-game) lists functions and variables to start with.

If a name ends in `_ovl` and a number, call the function only from code that runs in the same overlay. A hook on such a
function works at all times.

## Limits

- There is no C library. `printf`, `malloc` and `memcpy` do not exist.
- With co-op on, each Kirby takes the place of player 1 while the game runs its code. A hook on a function that
  runs for each Kirby changes every Kirby. A change to `gKirbyHp` from a function that runs once per frame changes only
  player 1.
- The game places its HUD and menus for a 4:3 picture. [`halberd_widescreen_factor`](api.md#halberd) returns how much wider
  the picture is.

## Work with another mod

A mod can offer functions and events to other mods. An event is a function that other mods attach their own functions to.

The mod that offers them:

```c
extern s32 gKirbyLives;

// A function other mods can call.
HALBERD_SECTION(".recomp_export") void lives_library_set(s32 lives) {
    gKirbyLives = lives + 1;
}

// An event other mods can attach to.
__attribute__((noinline, weak, used, section(".recomp_event"))) void lives_library_on_level(s32 lives) {}

HOOK_RETURN("func_800A9AA8") void after_level_setup(void) {
    lives_library_on_level(gKirbyLives - 1);
}
```

The mod that uses them has this line under `[manifest]` in its `mod.toml`:

```toml
dependencies = ["lives_library:1.0.0"]
```

Its code names the other mod's `id` in the section names:

```c
__attribute__((noinline, weak, section(".recomp_import.lives_library"))) void lives_library_set(s32 lives) {}

HALBERD_SECTION(".recomp_callback.lives_library:lives_library_on_level") void on_level(s32 lives) {
    if (lives < 33) lives_library_set(33);
}
```

| Section | Meaning |
| --- | --- |
| `.recomp_export` | Other mods can call the function. |
| `.recomp_event` | Other mods can attach functions to it. |
| `.recomp_import.<id>` | The function is in the mod with this `id`. |
| `.recomp_callback.<id>:<event>` | The function runs when the event of that mod is called. |

Start the names of exports and events with the `id` of your mod, so that they differ from those of other mods.

## Examples in the repository

The included mods are in [`recomp/mods`](../../recomp/mods). The code of each is in `src/mod.c`.

| Mod | Shows |
| --- | --- |
| `back-to-main-menu` | Adding a button to a menu |
| `kirby-tweaks` | Changing movement and health |
| `hud-tweaks` | Drawing on the HUD, and changing the view |
| `boss-battles-extended` | Changing which level the game starts next |

`co-op` is written in C++ and is part of the program. A mod cannot be made in the same way.
