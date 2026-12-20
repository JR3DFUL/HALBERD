<p align="center">
  <img src="recomp/dist/halberd-recomp.svg" alt="HALBERD app icon" width="128">
</p>

<p align="center">
  <img src="assets/halberd-logo.png" alt="HALBERD" width="400">
</p>

<p align="center">
  Play your own copy of <b>Kirby 64: The Crystal Shards</b> natively on Windows, Linux and macOS.
</p>

<p align="center">
  <a href="https://github.com/JR3DFUL/HALBERD/actions/workflows/release.yml"><img alt="Release build" src="https://github.com/JR3DFUL/HALBERD/actions/workflows/release.yml/badge.svg"></a>
  <a href="https://github.com/JR3DFUL/HALBERD/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/JR3DFUL/HALBERD?include_prereleases&label=release"></a>
  <a href="COPYING"><img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-blue"></a>
  <img alt="Platforms" src="https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-ff8fba">
</p>

> [!IMPORTANT]
> HALBERD does not include the game. You need your own legally obtained ROM of
> **Kirby 64: The Crystal Shards (USA)**, dumped from a cartridge you own. HALBERD is an
> unofficial, non-commercial fan project, not affiliated with, endorsed or sponsored by Nintendo
> or HAL Laboratory. Kirby, Kirby 64: The Crystal Shards and Nintendo 64 are their trademarks,
> used here only to say which game HALBERD works with.

## Download

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Or get the latest version for your system from the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest):
a Windows zip, a Linux tarball or AppImage, or a macOS app (Apple silicon). Each is portable: unpack
it and start `halberd-recomp`.

RecompLauncher installs, updates and starts HALBERD, and asks for your ROM on its setup screen.

To build it yourself instead, double-click the one-click file for your system in this repository:
**`Play HALBERD.bat`** (Windows), **`Play HALBERD.command`** (Mac) or **`play-halberd.sh`** (Linux).
The first time it installs what building needs (it asks first), builds HALBERD and starts it; after
that it starts HALBERD straight away.

## Getting started

1. **Open HALBERD** and pick your ROM when it asks. Only the USA release is supported: a `.z64`,
   `.v64` or `.n64` file in any byte order, or a `.zip` holding one. It's checked against the exact
   USA dump, and any other dump is refused with a message saying why.

   | Version | Game code | Size (.z64) | CRC32 (.z64) | SHA-1 |
   | ------- | --------- | ----------- | ------------ | ----- |
   | **US** (NTSC-U) | `NK4E` | 33,554,432 bytes | `20a1c120` | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

   You can also pass the ROM on the command line (`--rom=<path>`), or put it next to the program as
   `baserom.us.z64`.
2. **Play.** HALBERD remembers your ROM, so next time it starts straight into the game.

## Controls

| N64           | Keyboard          | Controller                              |
| ------------- | ----------------- | --------------------------------------- |
| D-pad         | Arrow keys        | D-pad                                   |
| Control stick | W A S D           | Left stick                              |
| A             | X                 | A (bottom face button)                  |
| B             | C                 | X (left face button)                    |
| Z             | Z                 | Either trigger                          |
| L / R         | A / S             | Shoulder buttons                        |
| C buttons     | I J K L           | Right stick (Y is also C-up, B C-right) |
| Start         | Enter             | Start                                   |

Kirby walks with the D-pad (the arrow keys) or the stick.

| Shortcut      | Keyboard              | Controller |
| ------------- | --------------------- | ---------- |
| Settings menu | Esc                   | Back       |
| Fullscreen    | F11 or Alt+Enter      |            |
| Quit          | Ctrl+Q                |            |

Every N64 button can be rebound in Esc > Controls, with a Keyboard and a Controller column: pick a
cell, then press the key or button. Up to four controllers work (Xbox, PlayStation, Switch Pro, ...).

## Features

- **Settings menu (Esc)**, where everything changes while you play.
- **Graphics:** resolution and supersampling, MSAA, widescreen (the world, menus and level select,
  with objects kept active past the old 4:3 edges), frame rates above 30 with RT64's in-between
  frames, texture filtering (N64 three-point, bilinear, nearest; 2D images separately), **xBRZ
  texture upscaling** (2x-6x, kept on disk after the first time) and an FPS counter.
- **Enhancements:** Kirby's movement (speed, infinite flight), no black border, a **crystal
  tracker** (the level's three shards under the lives counter), co-op (below), and your own
  GameShark-style patches from the `patches` folder.
- **Audio and controls:** volume; full remapping, stick deadzone and rumble.
- **RecompLauncher:** one-click setup, HALBERD's display and graphics settings on its game page,
  save backups, logs with its crash reports, and fullscreen in Big Picture mode.

## Co-op (experimental)

> [!WARNING]
> **Co-op is a large, experimental and still buggy feature set.** The game was made for one Kirby,
> and co-op teaches every part of it about up to four. Expect rough edges, and please report what
> you find (the level, what happened, and `halberd.log` from the data folder).

Switch it on in the menu's Enhancements. Then:

- **Up to four players**, each in Kirby 64's own minigame colours (pink, yellow, green, blue), with
  a split HUD. Every connected controller joins when a level starts; in a level, START on a
  controller joins, and holding START for two seconds leaves (players 2-4 can't open the menu).
  Everyone starts with 3 health; one Kirby going down doesn't end the level (the death song plays,
  then the level's music carries on where it was), only all of them.
- **Together:** a shared camera; a Kirby that has to be moved (left off screen, fallen into a pit,
  the lead too, or let out of a mouth far from where it was caught) flies there as a star with a
  twinkle instead of popping; doors take everyone along; partners appear on the title screen, the
  stage select's cast, in cutscenes (Theater too) and on the game over screen.
- **Kirby's Return to Dream Land / Super Star touches:** piggyback by landing on a standing Kirby's
  head (stacks lean back, merge, ride through doors, and the carrier's float tires faster); after
  eating, a kiss shares health (and the invincibility candy); inhale another player and spit them
  as a star or swallow them for their ability; throw or spit ability stars into each other to
  combine powers.
- **The game's helpers:** everyone rides Dedede (stacked, all steering), Waddle Dee's minecart,
  sled and raft (one vehicle, the others stacked on the lead); bosses get more health per player
  (a setting), and enemies pick a random Kirby.
- **Settings:** boss health per extra player, friendly fire, and whether riders tire the carrier's
  flight.

Known rough spots: real controllers beyond two have had little testing (`halberd.log` says why a
START didn't join), some helper and boss scenes were only tested in part, and odd placements can
still happen after teleports. The co-op paragraph in [`recomp/README.md`](recomp/README.md) has every
detail and what was and wasn't verified.

## Saves

Saves, `settings.toml` (every option, commented) and `halberd.log` (with the two runs before it)
live in the data folder:

- Windows: `%APPDATA%\halberd-recomp\`
- Linux: `~/.local/share/halberd-recomp/`
- macOS: `~/Library/Application Support/halberd-recomp/`
- RecompLauncher: `recompdata` in the game's own folder.

**Portable mode:** put an empty file named `portable.txt` next to the program, and HALBERD keeps
everything in a `halberd-data` folder beside it. Details: [`recomp/README.md`](recomp/README.md).

## Compatibility

Tested on Linux with the supported dump: every stage and area, every boss, both endings with the
credits, all cutscenes, the menus and the minigames were run without a crash or a hang (see
[`recomp/COVERAGE.md`](recomp/COVERAGE.md) for every target and what "run" means there). Audio,
saves, settings and controllers work. Windows (x64) and macOS (Apple silicon) build, start and run
the recompiler in CI, and the game has been played on Windows with an RTX 3080. The automated runs
use Linux with software rendering, so reports from more GPUs, Windows PCs and Macs are welcome.
Known gaps are listed under "Other platforms" and "Status" in [`recomp/README.md`](recomp/README.md).

## Building from source

Building needs no game files at all (no ROM, no decomp, no WSL): the program it makes recompiles
the game from your ROM when it starts.

**Linux** (Debian/Ubuntu packages; other distributions have the same ones):

```sh
sudo apt install cmake ninja-build clang lld python3 git \
     libsdl2-dev libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev
git clone https://github.com/JR3DFUL/HALBERD && cd HALBERD
recomp/build.sh
recomp/build/halberd-recomp /path/to/your/kirby64.z64
```

**Windows and macOS:** Visual Studio 2022 with clang-cl (Windows) or Xcode and Homebrew (macOS),
Python 3 and CMake. The steps are in [`recomp/README.md`](recomp/README.md), "Other platforms".

`build.sh` fetches the pinned dependencies and builds. The result holds nothing from the game, so it
can be shared as it is (`recomp/tools/package.py` makes the portable download, with the
`recomplauncher.json` manifest RecompLauncher reads).

## How it works

When HALBERD starts, it translates the code in your ROM into native code for your computer with
[N64Recomp](https://github.com/N64Recomp/N64Recomp) (in under a second), and runs it on
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime), with
[RT64](https://github.com/rt64/rt64) drawing the graphics. There is no install or build step for
players.

**No copyrighted assets are included.** None of Nintendo's assets (code, textures, audio, models,
text, ROM data) are checked into this repository, and none are in the program it builds or in its
downloads. The game's code is recompiled in memory from the ROM *you* supply each time HALBERD
starts, and nothing generated from it is stored or shipped; the game's graphics, sound and text are
read from that ROM while it runs.

**The decomp:** HALBERD does not use the source code of
[JR3DFUL/kirby64_decomp](https://github.com/JR3DFUL/kirby64_decomp) and does not need it to build or
run. The one thing that came from it is the symbol file in `recomp/symbols/`: the names, addresses
and sizes of the game's functions and variables, exported once from that decomp
(`recomp/tools/export_symbols.sh`, a maintainer tool) so the recompiled code has readable names.
Everything else is read from your ROM while HALBERD runs.

The name is a nod to [BattleShip](https://github.com/JRickey/BattleShip), the SSB64 port.

## Contributing

This project exists to preserve Kirby 64 and open it up for the larger Kirby fanbase to enjoy and
build on. Bug reports and pull requests are welcome. Keep game content out of the repository: no
ROMs, saves, extracted assets or anything generated from the ROM.

Claude (ew) was used as a tool to bring the project to where it is today, but contributions from
people passionate about this game are always welcome, and will always be valued over those of AI.

HALBERD is not affiliated with N64Recomp, N64ModernRuntime, RT64 or Zelda64Recomp, and is
independent of any other Kirby 64 recompilation. **Please don't report HALBERD problems to those
projects**; open an issue here instead. They are used as pinned, unmodified dependencies (see
[`recomp/README.md`](recomp/README.md)).

| Path | What |
| ---- | ---- |
| `recomp/` | **HALBERD**: the host application, build scripts, N64Recomp config, symbols, tools ([`recomp/README.md`](recomp/README.md)) |
| `docs/releases/` | Each release's notes (a version tag publishes the release with them) |
| `.github/workflows/` | CI (Linux, Windows and macOS builds) and the release workflow |
| `Makefile.pc`, `src/pc/`, `tools/pc/`, `port/`, `patches/`, `build.sh`, `docs/` | the earlier native port (libultraship), built from the decomp's sources; no longer developed (see [`docs/NATIVE_PORT.md`](docs/NATIVE_PORT.md)) |
| `archive/` | development history of that port |

## License

HALBERD is free software under the [GPL-3.0](COPYING) (GPL-3.0-or-later). The downloads also carry
the licences of everything linked into the program (N64ModernRuntime, N64Recomp, RT64, SDL2, xBRZ
and their bundled libraries) in their `licenses/` folder.
