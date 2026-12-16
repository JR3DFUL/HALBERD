<p align="center">
  <img src="assets/halberd-logo.png" alt="HALBERD" width="640">
</p>

# HALBERD

**HALBERD** is a PC version of **Kirby 64: The Crystal Shards** (N64, USA),
made by recompilation: when HALBERD starts, it translates the game's own
code from your ROM into native code for your computer with
[N64Recomp](https://github.com/N64Recomp/N64Recomp) (in under a second),
and runs it on
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime), with
[RT64](https://github.com/rt64/rt64) drawing the graphics. There is no
install or build step for players: pick your ROM and play. The name is a nod
to [BattleShip](https://github.com/JRickey/BattleShip), the SSB64 port.

You need your own copy of the game: a ROM of Kirby 64: The Crystal Shards
(USA). **No game files are included in this repository**: no ROM, no
graphics, sound or text, and no code generated from the ROM.

## How to play

1. Double-click the one-click file for your system in this folder:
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
   Ctrl+Q = quit. **Escape** (or a controller's Back button) opens the
   settings menu: graphics, higher frame rates, an FPS counter,
   enhancements (Kirby's speed, widescreen, no black border, co-op, and
   your own GameShark-style patches from the `patches` folder), audio and
   controls, changed while you play. **Co-op** (experimental, switch it on
   in Enhancements): in a level, press START on a second controller to drop
   in a second Kirby for half of player 1's health (hold START to drop
   out). One Kirby going down doesn't end the level, only both. Controllers (Xbox,
   PlayStation, Switch Pro, ...) work too, up to four players.

Saves and `settings.toml` (window, graphics, audio, key and controller
mapping, every option commented) live in the data folder:
`~/.local/share/halberd-recomp` on Linux, `%APPDATA%\halberd-recomp` on
Windows, `~/Library/Application Support/halberd-recomp` on macOS -- or
`halberd-data/` next to the program if you put a file named `portable.txt`
there. Details: [`recomp/README.md`](recomp/README.md).

## Status

On Linux the whole game runs: every stage and area, every boss, both
endings with the credits, all cutscenes, the menus and the minigames were
run without a crash or a hang -- see [`recomp/COVERAGE.md`](recomp/COVERAGE.md)
for every target and what "run" means there. Audio, saves, settings and
controllers work. Windows (x64) and macOS (Apple silicon) build, start and
run the recompiler in CI, but the game itself has only been played on
Linux, and only with
software rendering -- reports from real GPUs, Windows PCs and Macs are
welcome. Known gaps are listed under "Other platforms" and "Status" in
[`recomp/README.md`](recomp/README.md).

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
(`recomp/tools/package.py` makes the portable download).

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

| Version | SHA-1 |
|---------|-------|
| **US** -- NTSC-U | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

`.z64`, `.v64` and `.n64` byte orders are all accepted, zipped or not; any
other dump is refused with a message saying why.

## Not affiliated

HALBERD is not affiliated with N64Recomp, N64ModernRuntime, RT64 or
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
has readable names. Everything else comes from your ROM.

## Repository layout

| Path | What |
|------|------|
| `recomp/` | **HALBERD**: the host application, build scripts, N64Recomp config, symbols, tools ([`recomp/README.md`](recomp/README.md)) |
| `.github/workflows/` | CI: Linux, Windows and macOS builds |
| `Makefile.pc`, `src/pc/`, `tools/pc/`, `port/`, `patches/`, `build.sh`, `docs/` | the earlier native port (libultraship), built from the decomp's sources; no longer developed -- see [`docs/NATIVE_PORT.md`](docs/NATIVE_PORT.md) |
| `archive/` | development history of that port |
