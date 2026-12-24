# Modding guide

What do you want to change?

| | Make | Skills |
| --- | --- | --- |
| How the game looks or sounds | An [asset pack](#asset-packs) | An image, sound or music editor |
| Light and reflections with path tracing | A [lighting file](lighting.md) | A text editor |
| Kirby's colors | A line in a [text file](#kirby-colors) | A text editor |
| A value, such as health or lives | A [cheat](#cheats) | Finding a memory address |
| Levels, text or data in the ROM itself | A [ROM hack](#rom-hacks) | Kirby 64's own modding tools |
| How the game behaves | A [mod with code](#mods-with-code) | C |

Everything goes into HALBERD's data folder (**Open the Data Folder** on the General page). A pack, cheat or mod
for others to download can be one file or folder.

**Don't share the game's own files**: no ROMs, no dumped textures, models, music or sounds you didn't change
into something of your own. Share ROM hacks as `.bps` patches.

## Asset packs

An asset pack changes textures, pictures, models, music, sounds and the lighting of path tracing. It is a folder, or a `.zip` or
`.rtz` file, in the data folder's `asset_packs`. Esc > Add-Ons turns packs on and off and sets their order:
where two change the same thing, the upper one is used.

**Dump Assets** on that page saves everything there is to change in `asset_dump`, in a few seconds and
without playing:

| In `asset_dump` | |
| --- | --- |
| `textures/` | What models and particles are drawn with, by where they are used: `Levels/1-1/M11PLAIN01`, `Characters/100CB` |
| `pictures/` | Whole pictures: skies, menus, the HUD, text, cutscenes |
| `models/` | Models and rooms, in the game's own format: `Characters/100CB.bin` |
| `music/` | The songs, as `.mid`: `013 Pop Star.mid` |
| `sounds/` | `Effects`, and the `Instruments` the songs are played with, as `.wav` |
| `lighting.toml` | HALBERD's own lighting: [Lighting files](lighting.md) |
| `rt64.json` | RT64's list of the textures |

To make a pack:

1. Make a folder in `asset_packs`.
2. Copy the files you want to change into it. Keep their names, and `pictures`, `models`, `music` and
   `sounds` in folders of those names. Textures can be in any.
3. Edit them. Pictures and textures stay `.png` files, but can be any size.
4. Turn the pack on, or off and on again to see new changes.

The names are the game's own file numbers, as its other modding tools have them: `100DA_100DB_32x32.png`
is file DA of bank 1 with the colors of file DB. `10067-A10_16x16.png` is inside the model 10067, and
`P10002-D20_32x32.png` is a particle's.

The digits, health, stars and ability names in the HUD are pictures of their own, which the game puts into
the HUD's.

A model is the game's file for it, a geometry block: vertices, display lists and moving textures. Kirby 64's
other modding tools read and write the same. A changed one shows the next time the game loads it, and
uses the textures the game has; what a room is walked on is not in it.

For a song, put a recording in `music` as `.ogg` (Vorbis) or `.wav`, or an edited `.mid`, which the game
plays with its own instruments. Only the number in front of the name counts. A recording repeats where
the game's song does: all of it, or the part its `LOOPSTART` and `LOOPLENGTH` tags give, in samples. In a
`.mid`, controller 102 is where the repeat starts and 103 where it ends.

Sounds are played at 32,000 Hz with one channel; other `.wav` files are converted. Loop points in the file
are used.

Packs made with RT64's tools (with an `rt64.json`, or files named by hash) work too.

Don't share the dumped files themselves: they are the game's.

### Trying a pack out

- Turn the pack off and on again to load textures, pictures and sounds you changed. Models change the next time
  the game loads them, at the latest in the next level.
- `Nothing for the game found in it.` under the pack: no file in it has a name HALBERD knows. Compare them with
  those in `asset_dump`.
- A `.zip` has to hold the pack's files the same way its folder does.

## Kirby colors

The colors are in `mods/kirby-colors/colors.txt`, a line for each:

```
# Name = body, cheeks, eyes, feet
Ocean = 88D8F8, 6058F8, game, 6058F8
```

Colors are as in web pages (`RRGGBB`). The file explains what else cheeks and eyes can be. Restart HALBERD to see a
new one in the lists. Your changes stay when HALBERD is updated.

## Cheats

A cheat is a `.toml` file in the data folder's `cheats`. **Add a Code** on the Cheats page makes one for
you.

```toml
name = "Infinite health"
codes = """
810D6E50 40C0
"""
```

Codes are GameShark codes for the USA version, one per line. `#` starts a comment.

| Code | |
|---|---|
| `80aaaaaa 00vv` | Write a byte |
| `81aaaaaa vvvv` | Write two bytes |
| `D0aaaaaa 00vv`, `D1aaaaaa vvvv` | Run the next code if equal |
| `D2aaaaaa 00vv`, `D3aaaaaa vvvv` | Run the next code if not equal |
| `5000nnss vvvv` | Repeat the next code `nn` times, adding `ss` to the address and `vvvv` to the value |

A value with `?` in it is picked in the menu. One file can hold several cheats:
[`crystals.toml`](../recomp/cheats/crystals.toml) is an example.

Addresses are the same as the game's variables in
[`kirby.us.data.syms.toml`](../recomp/symbols/kirby.us.data.syms.toml): `gKirbyHp` is at `0x800D6E50`, so
`810D6E50 40C0` sets it.

## ROM hacks

HALBERD runs hacks of the USA version. It recompiles the game from the patched ROM, function by function: changed
levels, graphics and text work, and so do changes within the game's own functions. Don't count on code that was
added in new places in the ROM: HALBERD doesn't know there is a function there. A [mod with code](#mods-with-code) can do that.

1. Make your hack with Kirby 64's modding tools, as for an emulator. Start from a clean USA ROM in `.z64` format
   (its [checksum](../README.md#getting-started)).
2. Make a `.bps` patch from the clean ROM to yours, for example with
   [Floating IPS](https://github.com/Alcaro/Flips).
3. Put the `.bps` in `romhacks`, start HALBERD, turn it on under Esc > Add-Ons > ROM Hacks, and restart.

HALBERD makes a folder for the patch, with a `mod.json` where you can set its name, author and description. A
`lighting.toml` next to it lights it for path tracing. A hack has a save of its own.

| Message | |
| --- | --- |
| `This patch is for a different ROM.` | It wasn't made from the clean USA `.z64`. |
| `The patch file is damaged.` | Make or download it again. |

## Mods with code

A mod with code is written in C. It runs inside the game, next to the game's own code: it can call the game's
functions, read and change its variables, and run before, after or instead of any of its functions.

### What you need

- This repository. The names of the game's functions and variables are in `recomp/symbols`, and
  `recomp/mod-api/halberd_mod.h` has what a mod starts with.
- `clang` and `lld` that can build for MIPS. Ubuntu's `clang lld` packages and the
  [LLVM releases](https://github.com/llvm/llvm-project/releases) for Windows can. Apple's can't: use Homebrew's
  `llvm` and `lld`.
- `zip`, on Linux and macOS.
- On Windows, Visual Studio's C++ tools and Git Bash, started from an "x64 Native Tools Command Prompt for VS 2022"
  (`"C:\Program Files\Git\bin\bash.exe"`).
- `RecompModTool`, from N64Recomp. Build it once, with CMake and Ninja:

```sh
recomp/deps.sh
cmake -S third_party/N64Recomp -B build-modtool -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-modtool --target RecompModTool
export RECOMP_MOD_TOOL=$PWD/build-modtool/RecompModTool
```

### Your first mod

[`docs/mod-template`](mod-template) is a small mod that starts every level with more lives. Build it:

```sh
sh docs/mod-template/build.sh
```

Put `docs/mod-template/build/more_lives.nrm` in the `mods` folder, start HALBERD, turn on **More Lives** under
Esc > Add-Ons > Mods, and restart. Enter a level: the HUD shows 20 lives. The number can be changed under the mod.

To make your own, copy the folder within `docs`, or anywhere else and change the paths to `recomp` in `mod.toml` and
`build.sh`. Then give it an `id` and `mod_filename` of its own.

All of its code:

```c
#include "halberd_mod.h"

extern s32 gKirbyLives;  // one more than the HUD shows

HOOK("func_800A9AA8") void on_level_setup(u32 block, s32 kind) {
    const s32 lives = (s32)recomp_get_config_u32("lives") + 1;
    if (gKirbyLives < lives) gKirbyLives = lives;
}
```

- `extern` makes one of the game's variables yours to use. A function of the game is declared the usual way:
  `void play_sound(u32 id);`
- `HOOK` runs this each time before the game's `func_800A9AA8`, with the same arguments.
- `recomp_get_config_u32` reads the mod's option.

### Changing a function

| | |
| --- | --- |
| `HOOK("name")` | Runs before the function, with its arguments |
| `HOOK_RETURN("name")` | Runs after it. `recomphook_get_return_s32()` is what it returned. |
| `REPLACE` | Runs instead of the game's function with the same name as yours |

Hooks of several mods all run. Only one mod can replace a function, so use a hook where one is enough: more mods
will work together with yours.

What `halberd_mod.h` adds is explained in the file: the mod's options, chance, the width of the picture, and Kirby's
colors. There is no C library: no `printf`, `malloc` or `memcpy`. `recomp_alloc` and `recomp_free` are there if you
import them.

### Finding the function

Most of the game's functions and variables have no name yet, only their address: `func_800A9AA8`, `D_800BE500`. An
ending such as `_ovl7` is the part of the game it is in. That part is only in memory while it is needed, so call
such a function only from code that runs in the same part. Hooks on it are safe.

Good places to start:

| | |
| --- | --- |
| `func_80000510` | Runs once per game update, in menus as well |
| `func_800A9AA8` | A level's room is set up |
| `func_800F6AD4` | A level runs, from its start to its end. Its argument is 0 when it is played, 1 in a demo. |
| `func_800F61A0` | Each frame in a level |
| `change_kirby_hp`, `change_kirby_stars`, `change_kirby_lives` | Kirby's health, stars and lives change |
| `play_sound(id)` | Plays a sound |
| `gGameState` | What is on: 15 in a level, 33 in the Boss Battles |
| `gKirbyHp` | Kirby's health, as a float: 6.0 is full |
| `gKirbyLives` | His lives, one more than the HUD shows |
| `D_800BE500`, `D_800BE504` | The world and the stage, from 0 |
| `omCurrentObj` | The object that runs now. Its first word is its slot, for the tables with one entry per object. |

The included mods in [`recomp/mods`](../recomp/mods) are worth reading, each with its `src/mod.c`:

| Mod | Shows how to |
| --- | --- |
| `back-to-main-menu` | Add a button to a menu |
| `kirby-tweaks` | Change movement and health |
| `crystal-tracker` | Draw on the HUD |
| `boss-battles-extended` | Change what the game plays next |

Co-Op is not one to copy: it is C++ and part of the program.

### mod.toml

| `[manifest]` | |
| --- | --- |
| `id` | Its name for the computer: letters, digits and `_`. Never change it, or players lose their settings for it. |
| `version` | Three numbers: `1.0.0` |
| `display_name`, `short_description`, `description`, `authors` | What the menu shows |
| `game_id` | `kirby64` |
| `minimum_recomp_version` | The oldest HALBERD it works with |
| `dependencies` | Other mods it needs: `["their_id:1.0.0"]` |

Each `[[manifest.config_options]]` is a setting under the mod:

| `type` | Also needs | Read it with |
| --- | --- | --- |
| `Number` | `min`, `max`, `step`, `precision`, `percent`, `default` | `recomp_get_config_u32` (whole part) or `recomp_get_config_double` |
| `Bool` | `default` | `recomp_get_config_u32`: 0 or 1 |
| `Enum` | `options`, `default` | `recomp_get_config_u32`: its place in the list, from 0 |

```toml
[[manifest.config_options]]
id = "difficulty"
name = "Difficulty"
description = "How hard enemies hit."
type = "Enum"
options = ["Easy", "Normal", "Hard"]
default = "Normal"
```

Read an option each time you use it, not once at the start: players change them while they play.

### Testing

- After each build, copy the `.nrm` over the old one and restart HALBERD. A change to a mod with code never applies
  before that.
- To get to a level quickly, set `HALBERD_WARP=3-2` in the environment (or `3-2@1` for its second room). The first time
  you start a file, HALBERD goes straight there.
- If a mod can't be loaded, it is turned off, with the reason under its name on the Mods page. `halberd.log` says it too.

| Message | |
| --- | --- |
| `Function to be hooked does not exist`, `Reference symbol does not exist` | The name is not in `recomp/symbols`. |
| `Conflicts with other mod` | Both replace the same function. |
| `Mod requires a newer version of this project` | `minimum_recomp_version` is newer than HALBERD. |
| `Failed to parse mod's mod.json`, `Missing required field in mod.json` | Something in `mod.toml` is wrong. Build it again. |

- If the game crashes, `crash-report.txt` names the functions it was in.

### Working with the rest of HALBERD

- **Co-op:** each Kirby takes the game's place for player 1 while his code runs. What you change about Kirby from a hook on
  his own functions counts for every Kirby. Changing `gKirbyHp` once per update only reaches player 1.
- **Online:** only the mods that come with HALBERD work online.
- **Widescreen:** the game draws for 4:3. `halberd_widescreen_factor()` says how much wider the picture is.
- **Achievements:** mods don't turn them off.

### Sharing it

Share the `.nrm`. Say which HALBERD version it needs, and link the source if you can. A mod may also bring textures'
light with a `lighting.toml` ([more](lighting.md)).

To get a mod into HALBERD itself, open a pull request with its folder in `recomp/mods`, its code in `src`, and what
`recomp/mod-api/build.sh <folder>` makes.
