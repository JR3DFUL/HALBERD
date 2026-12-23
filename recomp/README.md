# halberd-recomp

This folder is the program itself. It recompiles Kirby 64: The Crystal Shards (USA) from the player's
ROM each time it starts, using [N64Recomp](https://github.com/N64Recomp/N64Recomp),
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) and
[RT64](https://github.com/rt64/rt64). No game code or assets are in this repository or in the
downloads.

HALBERD is not affiliated with those projects. Report HALBERD problems here, not to them.

- [Building](#building)
- [Running](#running)
- [Mods](#mods)
- [Cheats](#cheats)
- [Testing](#testing)
- [Making a release](#making-a-release)
- [Source files](#source-files)
- [Dependencies](#dependencies)
- [Known gaps](#known-gaps)

## Building

`Play HALBERD.bat` (Windows), `Play HALBERD.command` (macOS) and `play-halberd.sh` (Linux) in the
main folder install the build tools, build HALBERD and start it. To build by hand:

### Linux

```sh
sudo apt install cmake ninja-build clang lld python3 curl git \
     libsdl2-dev libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev
recomp/build.sh
recomp/build/halberd-recomp /path/to/your/kirby64.z64
```

`cmake --install recomp/build --prefix ~/.local` installs it with a desktop entry.

### Other platforms

**Windows (x64).** Install Visual Studio 2022 with "Desktop development with C++" and "C++ Clang tools
for Windows", Python 3 and Git for Windows. In Git Bash, run `recomp/deps.sh`. Then, in an "x64 Native
Tools Command Prompt for VS 2022":

```bat
"C:\Program Files\Git\bin\bash.exe" recomp/tools/librashader.sh third_party/librashader-lib
cmake -S recomp -B recomp\build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
      -DHALBERD_LIBRASHADER=third_party\librashader-lib\librashader.dll
ninja -C recomp\build halberd-recomp
```

**macOS (Apple silicon).** Install Xcode and Homebrew's `cmake ninja sdl2`, then run `recomp/build.sh`.
Xcode 26 also needs `xcodebuild -downloadComponent MetalToolchain`.

## Running

    halberd-recomp [options] [ROM]

| Option | |
|---|---|
| `--rom ROM` | The ROM to use. Without it, HALBERD uses the one it kept, or asks. |
| `--japanese-rom ROM` | The Japanese game's ROM, for Esc > Add-Ons > Asset Packs > Japanese Version. |
| `--data-dir DIR` | Where saves, settings, mods and logs go. |
| `--settings FILE` | Use another settings file. |
| `--fullscreen`, `--windowed` | Override the setting for this run. |
| `--help` | All options. |

Settings are in `settings.toml` in the data folder, with a comment for each one. It is read at startup,
so edit it while HALBERD is closed. Mistakes are reported in the log and the default is used.

The log is `halberd.log` in the data folder, or the terminal if there is one. After a crash,
`crash-report.txt` is written there too.

More controller mappings can go in `gamecontrollerdb.txt` in the data folder.

## Mods

A mod is a folder with a `mod.json`, or an `.nrm` file, in the data folder's `mods`.
[`docs/mod-template`](../docs/mod-template) is a small example with a build script. Mods can hook or
replace game functions by the names in `symbols/`. Turning on a mod with code needs a restart.

A ROM hack made as a `.bps` patch for the USA version works too: put the `.bps` file in `romhacks`, start
HALBERD, turn it on and restart. Your ROM isn't changed. One can be on at a time, and each has its own
save.

To add Kirby colors or change them, edit `mods/kirby-colors/colors.txt` in the data folder and restart.
Your changes stay when HALBERD is updated.

The included mods are the folders in `recomp/mods`, each with its code in `src`. Without its folder a mod
is gone from HALBERD, and the others still work. After changing one, run `recomp/mod-api/build.sh <folder>`
and commit what it makes. What a mod can use of HALBERD is in `recomp/mod-api/halberd_mod.h`.

Co-Op is written in C++ instead: its `src` is compiled into the program when HALBERD is built
(`src/native_mods.hpp`), so after changing or removing it, build HALBERD again.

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
| `lighting.toml` | HALBERD's own lighting: [`docs/lighting.md`](../docs/lighting.md) |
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
[`cheats/crystals.toml`](cheats/crystals.toml) is an example.

## Testing

`recomp/tools/ci-linux.sh`, `ci-windows.sh` and `ci-macos.sh` build HALBERD and run the checks that
GitHub runs. They need no ROM.

These need a ROM:

| | |
|---|---|
| `KIRBY_INPUT_SCRIPT` | Plays scripted input. The syntax is at the top of `src/input_script.cpp`. |
| `HALBERD_TEST_PADS` | Plugs in virtual controllers (`src/test_pads.cpp`). |
| `HALBERD_WARP=3-2` | Starts in a stage (`src/test_aids.cpp`). |
| `tools/coverage/coverage.py` | Runs every stage, boss and cutscene. Results are in [COVERAGE.md](COVERAGE.md). |

On Linux without a screen or graphics card, use Xvfb and Mesa's lavapipe:

```sh
Xvfb :99 -screen 0 1280x1024x24 &
export DISPLAY=:99 SDL_AUDIODRIVER=dummy
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
recomp/build/halberd-recomp --renderer-test=4
```

## Making a release

1. Set `kVersion` in `src/halberd.hpp`.
2. Write the release notes in `docs/releases/v<version>.md`.
3. Commit both and push.
4. On GitHub, open Actions > release > Run workflow, and enter the tag, for example `v0.3.0`.

GitHub builds the Windows, Linux and macOS downloads and publishes the release. If it has no Mac
free, choose macOS "without" to publish without that download. To add it later, run the workflow from
the release's tag with macOS "add".

A tag like `v0.4.0-beta1` makes a pre-release. To make one download by hand, run
`recomp/tools/package.py --build-dir recomp/build`.

## Source files

Each file in `src/` starts with a comment that explains how it works.

| | |
|---|---|
| `main.cpp` | Startup, command line, window, crash reports |
| `game_code.cpp` | Recompiles the game and connects HALBERD's hooks |
| `rt64_context.cpp` | Drawing, through RT64 |
| `mods.cpp`, `cheats.cpp` | Mods, ROM hacks and cheats |
| `add_ons.cpp` | Changes to mods and cheats from the menu, online the host's for everyone |
| `online.cpp`, `online_net.cpp`, `online_sync.cpp` | Online: the room, the connection, the game in step |
| `visitors.cpp` | Online with a game on each PC: the others' Kirbys, going along with the host |
| `mod_exports.cpp`, `native_mods.cpp` | What mods can use of HALBERD |
| `kirby_looks.cpp`, `kirby_draw.cpp` | Kirby in other colors |
| `menu.cpp`, `settings.cpp` | The menu and `settings.toml` |
| `menu_widescreen.cpp`, `border_zoom.cpp`, `interp_guard.cpp` | Widescreen, Remove Black Border, frame rate |
| `shader_filters.cpp`, `texture_upscale.cpp` | Screen and texture filters |
| `picture_tap.cpp` | Lets the two below draw inside RT64's own frame, RT64 unchanged |
| `path_trace_capture.cpp`, `path_trace_render.cpp` | Path tracing: the scene from the game's display lists; tracing and lighting it |
| `picture_effects.cpp` | The effects, and reflections with path tracing |
| `asset_packs.cpp`, `picture_packs.cpp` | Asset packs: textures, and whole pictures |
| `sound_packs.cpp`, `sound_files.cpp` | Asset packs: music and sounds |
| `model_packs.cpp` | Asset packs: models |
| `asset_dump.cpp`, `model_files.cpp` | Dump Assets, straight from the ROM |
| `lighting.cpp` | `lighting.toml` files, for path tracing |
| `japanese.cpp` | Pictures of the Japanese game, from the player's ROM of it |
| `input.cpp`, `audio.cpp` | Controllers and sound |

`kirby64.toml` and `symbols/` tell N64Recomp where the game's functions are. They hold names, addresses
and sizes, exported from our own decomp.

## Dependencies

`deps.sh` downloads these into `third_party/`. They are used unmodified.

| Project | Commit | License |
|---|---|---|
| N64Recomp | `598ce2080004a5672d604dceadbda436045307b7` | MIT |
| N64ModernRuntime | `e4342ae030a9d94aa97a81aafd3368ed7daa74df` | GPL-3.0 |
| RT64 | `d9817c68ffd7328cd0af383af124971489366e18` | MIT |
| xBRZ (from PPSSPP) | `cff8ff8fc30f6402ce731dc8cd92848865925974` | GPL-3.0 |
| RecompAchievements | `3b95f14d195a56e24cc12608d52b408398bd561a` | Recomp Achievements License 1.0, used under GPL-3.0 |
| librashader 0.12.0 | `87e8a97b50516d997defeaa168173dcd185d4022` | MPL-2.0 or GPL-3.0 (header: MIT) |

HALBERD is GPL-3.0-or-later. Some files are adapted from Zelda64Recomp (GPL-3.0) and say so at the top.

## Known gaps

- macOS builds and starts, but nobody has reported playing on it. Shader filters don't work there.
- Intel Macs are untested.
- Co-op has had little testing with more than two controllers.
- Achievements can still be earned with mods on.
