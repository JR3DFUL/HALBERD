# API

This page lists the functions that mods with code can call, and functions, variables and structures to start with.

HALBERD has no events of its own. Use [hooks](patches.md#hooks-and-replacements).

## Imports

[`halberd_mod.h`](../../recomp/mod-api/halberd_mod.h) declares the functions marked with "Yes" in the column **Header**.
Declare the others in your code with `IMPORT(return type, name, (arguments))`:

```c
IMPORT(char*, recomp_get_config_string, (const char* option))
IMPORT(void, recomp_free_config_string, (char* text))
```

## Options

| Function | Header | Returns or does |
| --- | --- | --- |
| `u32 recomp_get_config_u32(const char* option)` | Yes | A Bool as 0 or 1, the position of an Enum's option from 0, or the whole part of a Number |
| `double recomp_get_config_double(const char* option)` | Yes | A Number |
| `char* recomp_get_config_string(const char* option)` | No | A String. Free it with `recomp_free_config_string`. |
| `void recomp_free_config_string(char* text)` | No | Frees a string from any function on this page |

## Return values

Call these only in a `HOOK_RETURN` function. They return what the game's function returned.

| Function | Header |
| --- | --- |
| `s32 recomphook_get_return_s32(void)` | Yes |
| `void* recomphook_get_return_ptr(void)` | Yes |
| `recomphook_get_return_` followed by `u32`, `s16`, `u16`, `s8`, `u8`, `s64`, `u64`, `float` or `double` | No |

## HALBERD

| Function | Header | Returns or does |
| --- | --- | --- |
| `u32 halberd_random(void)` | Yes | A random number |
| `f32 halberd_widescreen_factor(void)` | Yes | The width of the picture compared to 4:3. 1 at 4:3. |
| `f32 halberd_picture_cut(void)` | Yes | How many of the lines 10 to 230 the picture leaves out at the top, and at the bottom. 0 without Remove Black Border. |
| `f32 halberd_picture_scale(void)` | Yes | How many lines of the picture show one line of the game: 1 at the original resolution, 6 at 1440p. |
| `u32 halberd_hud_width(void)` | Yes | The width in pixels of the co-op HUD with HUD Layout set to Side by Side. 0 while that HUD is not used. |
| `u16* halberd_hud_picture(void)` | Yes | The picture of that HUD: RGBA5551, 48 rows, 1024 pixels from one row to the next. |
| `void halberd_set_full_health(s32 health)` | Yes | Sets the most health of a Kirby for co-op, 1 to 6. Does not change `gKirbyHp`. |
| `s32 halberd_game_kirby(s32 color, KirbyLook* out)` | Yes | Copies one of the game's four Kirby colors to `out`: 0 pink, 1 yellow, 2 green, 3 blue. Returns 1, or 0 if they are not loaded yet. |
| `void halberd_set_kirby(s32 player, const KirbyLook* look)` | Yes | Sets the colors of a player's Kirby, player 0 to 3. `0` as `look` restores them. |

The header also declares `halberd_mod_on`, `halberd_option_pick`, `halberd_option_line` and `halberd_option_unread`. They
are for the mods that come with HALBERD.

## Memory

| Function | Header | Returns or does |
| --- | --- | --- |
| `void* recomp_alloc(u32 size)` | No | Memory of `size` bytes |
| `void recomp_free(void* memory)` | No | Frees memory from `recomp_alloc` |

## Files and mods

Free the strings with `recomp_free_config_string`.

| Function | Header | Returns or does |
| --- | --- | --- |
| `char* recomp_get_mod_folder_path(void)` | No | Path of the `mods` folder |
| `char* recomp_get_mod_file_path(void)` | No | Path of your mod |
| `char* recomp_get_save_file_path(void)` | No | Path of the save |
| `void recomp_get_mod_version(u32* major, u32* minor, u32* patch)` | No | Writes the version of your mod |
| `u32 recomp_is_dependency_met(const char* id)` | No | 0: the dependency is loaded. 1: it is not in your manifest. 2: it is not loaded. 3: its version is too old. |

## Functions of the game

| Function | Runs or does |
| --- | --- |
| `func_80000510` | Runs once per game update, also in menus |
| `func_800A9AA8(u32 block, s32 kind)` | Sets up a room of a level |
| `func_800F6AD4(s32 demo)` | Runs a level from start to end. `demo` is 0 when a player plays. |
| `func_800F61A0` | Runs each frame of a level |
| `change_kirby_hp`, `change_kirby_stars`, `change_kirby_lives` | Change Kirby's health, stars and lives |
| `play_sound(u32 id)` | Plays a sound |

## Variables of the game

| Variable | Type | Contents |
| --- | --- | --- |
| `gGameState` | `s32` | 15 in a level, 33 in the Boss Battles |
| `gKirbyHp` | `f32` | Kirby's health. 6.0 is full. |
| `gKirbyLives` | `s32` | Kirby's lives. One more than the HUD shows. |
| `D_800BE500` | `s32` | The world, from 0 |
| `D_800BE504` | `s32` | The stage, from 0 |
| `omCurrentObj` | Pointer | The object that runs now. Its first 4 bytes are its slot number, the index in the game's tables with one entry per object. |

## KirbyLook

| Field | Type | Contents |
| --- | --- | --- |
| `body` | `u16[16]` | Palette of the body, in the format RGBA5551: 5 bits each for red, green and blue, and 1 bit for opacity |
| `arms`, `feet` | `u32` | Colors as `0xRRGGBB00` |
| `whole_eyes` | `u32` | 1: the whole eye has color 13 of `body`, its shine color 4 and its edge color 7. 0: the game's eyes. |
