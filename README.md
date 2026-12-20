<p align="center">
  <img src="assets/halberd-logo.png" alt="HALBERD" width="640">
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

# HALBERD

**HALBERD** is an unofficial, non-commercial fan project that lets you play
your own copy of **Kirby 64: The Crystal Shards** (N64, USA) on PC, by
recompilation: when HALBERD starts, it translates the code in your ROM into
native code for your computer with
[N64Recomp](https://github.com/N64Recomp/N64Recomp) (in under a second),
and runs it on
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime), with
[RT64](https://github.com/rt64/rt64) drawing the graphics. There is no
install or build step for players: pick your ROM and play. The name is a nod
to [BattleShip](https://github.com/JRickey/BattleShip), the SSB64 port.

You need your own legally obtained copy of the game: a ROM of Kirby 64:
The Crystal Shards (USA) dumped from a cartridge you own. **No game files
are included in this repository or in HALBERD's downloads**: no ROM, no
graphics, sound or text, and no code generated from the ROM.

## How to play

1. Get HALBERD one of these ways:
   - a portable download from the releases (Windows zip, Linux tarball or
     AppImage, macOS app), or through
     [RecompLauncher](https://recomplauncher.com), which installs it and
     asks for your ROM on its setup screen;
   - or double-click the one-click file for your system in this folder:
     **`Play HALBERD.bat`** (Windows), **`Play HALBERD.command`** (Mac) or
     **`play-halberd.sh`** (Linux). The first time, it installs what
     building needs (it asks first), builds HALBERD and starts it -- that
     takes a while once; after that it starts HALBERD straight away.
2. HALBERD asks for your ROM (a `.z64`, `.v64` or `.n64` file of the USA
   release, or a `.zip` holding one) and checks it; after that it
   remembers it. You can also pass the ROM on the command line, or put it
   next to the program as `baserom.us.z64`.
3. Play. Keyboard: arrow keys = D-pad (**this is what moves Kirby**),
   X / C / Z = A / B / Z, Return = START, W A S D = stick,
   I J K L = C buttons, A / S = L / R; F11 or Alt+Enter = fullscreen,
   Ctrl+Q = quit. Controllers (Xbox, PlayStation, Switch Pro, ...) work
   too, up to four. **Escape** (or a controller's Back button) opens the
   settings menu, where everything changes while you play.

Saves and `settings.toml` (every option, commented) live in the data
folder: `~/.local/share/halberd-recomp` on Linux,
`%APPDATA%\halberd-recomp` on Windows,
`~/Library/Application Support/halberd-recomp` on macOS -- or
`halberd-data/` next to the program if you put a file named `portable.txt`
there (RecompLauncher keeps them in the game's own folder). Details:
[`recomp/README.md`](recomp/README.md).

## What's in the menu

- **Graphics**: resolution and supersampling, MSAA, widescreen (the world,
  menus and level select, with objects kept active past the old 4:3
  edges), frame rates above 30 with RT64's in-between frames, texture
  filtering (N64 three-point, bilinear, nearest; 2D images separately),
  **xBRZ texture upscaling** (2x-6x, kept on disk after the first time),
  an FPS counter, and **path tracing (beta)**: ray traced sun and sky light,
  soft shadows and one coloured bounce over the game's picture, in the
  style of DarioSamo's RT64 ray tracing.
- **Enhancements**: Kirby's movement (speed, infinite flight), no black
  border, a **crystal tracker** (the level's three shards under the lives
  counter), co-op (below), and your own GameShark-style patches from the
  `patches` folder.
- **Audio** and **Controls**: volumes; a remapping table for every N64
  button with a Keyboard and a Controller column (pick a cell, press the
  key or button), stick deadzone, rumble.

## Co-op (experimental)

> **Co-op is a large, experimental and still buggy feature set.** The game
> was made for one Kirby, and co-op teaches every part of it about up to
> four. Expect rough edges, and please report what you find (the level,
> what happened, and `halberd.log` from the data folder).

Switch it on in the menu's Enhancements. Then:

- **Up to four players**, each in Kirby 64's own minigame colours (pink,
  yellow, green, blue), with a split HUD. Every connected controller joins
  when a level starts; in a level, START on a controller joins, and holding
  START for two seconds leaves (players 2-4 can't open the menu). Everyone
  starts with 3 health; one Kirby going down doesn't end the level (the
  death song plays, then the level's music carries on where it was), only
  all of them.
- **Together**: a shared camera; a Kirby that has to be moved (left off
  screen, fallen into a pit, the lead too, or let out of a mouth far from
  where it was caught) flies there as a star with a twinkle instead of
  popping; doors take everyone along; partners appear on the
  title screen, the stage select's cast and in cutscenes (Theater too).
- **Kirby's Return to Dream Land / Super Star touches**: piggyback by
  landing on a standing Kirby's head (stacks lean back, ride through doors,
  the carrier's float tires faster); after eating, a kiss shares health
  (and the invincibility candy); inhale another player and spit them as a
  star or swallow them for their health and ability; throw or spit
  ability stars into each other to combine powers.
- **The game's helpers**: everyone rides Dedede (stacked, all steering),
  Waddle Dee's minecart, sled and raft (one vehicle, the others stacked
  on the lead); bosses get more
  health per player (a setting), and enemies pick a random Kirby.
- **Settings**: boss health per extra player and friendly fire; every
  player in use is in the cutscenes too.

Known rough spots: real controllers beyond two have had little testing
(`halberd.log` says why a START didn't join), some helper and boss scenes
were only tested in part, and odd placements can still happen after
teleports -- see the co-op paragraph in
[`recomp/README.md`](recomp/README.md) for every detail and what was and
wasn't verified.

## Status

Compatibility, tested on Linux with the supported dump: every stage and
area, every boss, both endings with the credits, all cutscenes, the menus
and the minigames were run without a crash or a hang -- see [`recomp/COVERAGE.md`](recomp/COVERAGE.md)
for every target and what "run" means there. Audio, saves, settings and
controllers work. Windows (x64) and macOS (Apple silicon) build, start and
run the recompiler in CI, and the game has been played on Windows with an
RTX 3080; the automated runs use Linux with software rendering, so reports
from more GPUs, Windows PCs and Macs are welcome. Known gaps are listed
under "Other platforms" and "Status" in [`recomp/README.md`](recomp/README.md).

## Build from source

Building needs no game files at all (no ROM, no decomp, no WSL): the
program it makes recompiles the game from your ROM when it starts.

**Linux** (Debian/Ubuntu packages; other distributions have the same ones):

    sudo apt install cmake ninja-build clang lld python3 git \
         libsdl2-dev libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev
    git clone https://github.com/JR3DFUL/HALBERD && cd HALBERD
    recomp/build.sh
    recomp/build/halberd-recomp /path/to/your/kirby64.z64

**Windows and macOS**: Visual Studio 2022 with clang-cl (Windows) or Xcode
and Homebrew (macOS), Python 3 and CMake -- step by step in
[`recomp/README.md`](recomp/README.md), "Other platforms".

`build.sh` fetches the pinned dependencies and builds. The result holds
nothing from the game, so it can be shared as it is
(`recomp/tools/package.py` makes the portable download, with the
`recomplauncher.json` manifest RecompLauncher reads).

## About

This project exists to preserve Kirby 64 and open it up for the larger
Kirby fanbase to enjoy and build on.

Claude (ew) was used as a tool to bring the project to where it is today,
but contributions from people passionate about this game are always
welcome, and will always be valued over those of AI.

## No copyrighted assets are included in this repository

**None of Nintendo's assets (code, textures, audio, models, text, ROM data)
are checked into this repo, and none are in the program it builds.** The
game's code is recompiled from a ROM that *you* supply, in memory, each
time HALBERD starts -- nothing generated from it is stored or shipped --
and the game's graphics, sound and text are read from that ROM while it
runs. If you do not own a legal copy of Kirby 64: The
Crystal Shards for the Nintendo 64, you cannot build or run this project.

The supported dump:

| Version | Game code | Size (.z64) | CRC32 (.z64) | SHA-1 |
|---------|-----------|-------------|--------------|-------|
| **US** -- NTSC-U | `NK4E` | 33,554,432 bytes | `20a1c120` | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

`.z64`, `.v64` and `.n64` byte orders are all accepted, zipped or not; any
other dump is refused with a message saying why.

## Not affiliated

HALBERD is an unofficial, non-commercial fan project. It is **not
affiliated with, endorsed by or sponsored by Nintendo or HAL Laboratory**.
Kirby, Kirby 64: The Crystal Shards and Nintendo 64 are trademarks of
Nintendo and HAL Laboratory, used here only to say which game HALBERD works
with.

HALBERD is also not affiliated with N64Recomp, N64ModernRuntime, RT64 or
Zelda64Recomp, and is independent of any other Kirby 64 recompilation.
**Please do not report HALBERD problems to those projects**; open an issue
here instead. They are used as pinned, unmodified dependencies (see
[`recomp/README.md`](recomp/README.md)).

## Relationship to the decomp

HALBERD does not use the source code of
[JR3DFUL/kirby64_decomp](https://github.com/JR3DFUL/kirby64_decomp) and does
not need it to build or run. The one thing that came from it is the symbol
file in `recomp/symbols/`: the names, addresses and sizes of the game's
functions and variables, exported once from that decomp
(`recomp/tools/export_symbols.sh`, a maintainer tool) so the recompiled code
has readable names. Everything else is read from your ROM while HALBERD
runs.

## Repository layout

| Path | What |
|------|------|
| `recomp/` | **HALBERD**: the host application, build scripts, N64Recomp config, symbols, tools ([`recomp/README.md`](recomp/README.md)) |
| `.github/workflows/` | CI: Linux, Windows and macOS builds |
| `Makefile.pc`, `src/pc/`, `tools/pc/`, `port/`, `patches/`, `build.sh`, `docs/` | the earlier native port (libultraship), built from the decomp's sources; no longer developed -- see [`docs/NATIVE_PORT.md`](docs/NATIVE_PORT.md) |
| `archive/` | development history of that port |
