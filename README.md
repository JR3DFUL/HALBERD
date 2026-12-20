<p align="center">
  <img src="assets/halberd-icon.png" alt="HALBERD icon" width="128">
</p>

<p align="center">
  <img src="assets/halberd-logo.png" alt="HALBERD" width="560">
</p>

<p align="center">
  Kirby 64: The Crystal Shards for Windows, Linux and macOS, recompiled from your own ROM.
</p>

<p align="center">
  <a href="https://github.com/JR3DFUL/HALBERD/actions/workflows/release.yml"><img alt="Release build" src="https://github.com/JR3DFUL/HALBERD/actions/workflows/release.yml/badge.svg"></a>
  <a href="https://github.com/JR3DFUL/HALBERD/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/JR3DFUL/HALBERD?include_prereleases&label=release"></a>
  <a href="COPYING"><img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-blue"></a>
  <img alt="Platforms" src="https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-ff8fba">
</p>

> [!IMPORTANT]
> HALBERD does not include the game. You need a legal dump of **Kirby 64: The Crystal Shards
> (USA)** from a cartridge you own. HALBERD is an unofficial fan project and is not affiliated with
> or endorsed by Nintendo or HAL Laboratory. Kirby is a trademark of Nintendo and HAL Laboratory.

## Download

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Or download it from the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest):

- Windows: `.zip`
- Linux: `.tar.xz` or `.AppImage`
- macOS (Apple silicon): `.zip`

No installation is needed. RecompLauncher asks for your ROM during setup.

To build it yourself, run the script for your system: `Play HALBERD.bat` (Windows),
`Play HALBERD.command` (macOS) or `play-halberd.sh` (Linux). The first run installs the build tools
(after asking) and builds HALBERD.

## Getting started

1. Start HALBERD and select your ROM. Only the USA version is supported, as a `.z64`, `.v64` or
   `.n64` file, or a `.zip` containing one. Other versions are rejected.

   | Version | Game code | Size (.z64) | CRC32 (.z64) | SHA-1 |
   | ------- | --------- | ----------- | ------------ | ----- |
   | USA | `NK4E` | 33,554,432 bytes | `20a1c120` | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

   You can also pass the ROM with `--rom=<path>`, or place it next to the program as
   `baserom.us.z64`.
2. HALBERD remembers the ROM for later runs.

## Controls

| N64           | Keyboard   | Controller                              |
| ------------- | ---------- | --------------------------------------- |
| D-pad         | Arrow keys | D-pad                                   |
| Control stick | W A S D    | Left stick                              |
| A             | X          | A (bottom face button)                  |
| B             | C          | X (left face button)                    |
| Z             | Z          | Either trigger                          |
| L / R         | A / S      | Shoulder buttons                        |
| C buttons     | I J K L    | Right stick (Y is also C-up, B C-right) |
| Start         | Enter      | Start                                   |

Kirby moves with the D-pad or the stick.

| Shortcut      | Keyboard         | Controller |
| ------------- | ---------------- | ---------- |
| Settings menu | Esc              | Back       |
| Fullscreen    | F11 or Alt+Enter |            |
| Quit          | Ctrl+Q           |            |

All N64 buttons can be remapped in Esc > Controls. Up to four controllers are supported.

## Features

- **Graphics:** resolution scaling, supersampling, MSAA, widescreen, frame rates above 30
  (interpolated), texture filtering, xBRZ texture upscaling, FPS counter.
- **Enhancements:** Kirby speed, infinite flight, black border removal, crystal tracker,
  GameShark-style patches (from the `patches` folder).
- **Audio and controls:** volume, button remapping, stick deadzone, rumble.
- **RecompLauncher support:** setup, settings on the game page, save backups, logs in crash
  reports, fullscreen in Big Picture mode, and
  [Recomp Achievements](https://github.com/elripalda/RecompAchievements) (once a list for Kirby 64
  exists).

Settings apply immediately.

## Co-op (experimental)

> [!WARNING]
> Co-op is experimental and has known bugs. To report one, include the level, what happened, and
> `halberd.log` from the data folder.

Enable it in Esc > Enhancements.

- 1 to 4 players, each with its own colour and HUD section.
- Press START on a controller to join. Hold START for 2 seconds to leave.
- Each player starts with 3 health. The level ends only when all players are down.
- Shared camera. Players who fall behind or into a pit fly back to the group.
- Jump on another player to ride on their head. Stacks of riders go through doors together.
- After eating food, touch another player to share health.
- Players can inhale and spit each other, and combine ability stars.
- Everyone can ride King Dedede and Waddle Dee's vehicles.
- Settings: boss health per extra player, friendly fire, and "Riders tire flight" (riders shorten the carrier's flight).

Known issues: little testing with more than two controllers, and some boss and helper scenes were
only partly tested. Details are in [`recomp/README.md`](recomp/README.md).

## Saves

Saves, `settings.toml` and `halberd.log` are stored in the data folder:

- Windows: `%APPDATA%\halberd-recomp\`
- Linux: `~/.local/share/halberd-recomp/`
- macOS: `~/Library/Application Support/halberd-recomp/`
- RecompLauncher: `recompdata` in the game's folder

To keep them next to the program instead, create an empty file named `portable.txt` there. HALBERD
then uses a `halberd-data` folder beside it.

## Compatibility

Tested on Linux with the USA dump: all stages, bosses, cutscenes and minigames, and both endings,
run without crashes ([`recomp/COVERAGE.md`](recomp/COVERAGE.md)). Windows and macOS builds are
tested in CI, and the game has been played on Windows with an RTX 3080. Reports from other hardware
are welcome. Known gaps are listed in [`recomp/README.md`](recomp/README.md).

## Building from source

No game files are needed to build. On Debian or Ubuntu:

```sh
sudo apt install cmake ninja-build clang lld python3 git \
     libsdl2-dev libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev
git clone https://github.com/JR3DFUL/HALBERD && cd HALBERD
recomp/build.sh
recomp/build/halberd-recomp /path/to/your/kirby64.z64
```

Windows and macOS instructions are in [`recomp/README.md`](recomp/README.md) under "Other
platforms". `recomp/tools/package.py` builds the portable downloads.

## How it works

At startup, HALBERD recompiles the game code in your ROM to native code with
[N64Recomp](https://github.com/N64Recomp/N64Recomp), then runs it on
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) with
[RT64](https://github.com/rt64/rt64) for graphics. This takes under a second.

The repository and the downloads contain no Nintendo code or assets. The recompiled code exists only
in memory, and graphics, sound and text are read from your ROM while the game runs.

The function and variable names in `recomp/symbols/` were exported from
[JR3DFUL/kirby64_decomp](https://github.com/JR3DFUL/kirby64_decomp). No other part of the decomp is
used.

The name references [BattleShip](https://github.com/JRickey/BattleShip), the SSB64 port.

## Contributing

This project exists to preserve Kirby 64 and open it up for the larger Kirby fanbase to enjoy and
build on. Bug reports and pull requests are welcome. Do not add ROMs, saves, extracted assets or
anything generated from the ROM.

Claude (ew) was used as a tool to bring the project to where it is today, but contributions from
people passionate about this game are always welcome, and will always be valued over those of AI.

Report HALBERD issues here, not to N64Recomp, N64ModernRuntime, RT64 or Zelda64Recomp. HALBERD is not
affiliated with those projects or with any other Kirby 64 recompilation.

| Path | Contents |
| ---- | -------- |
| `recomp/` | HALBERD: source, build scripts, N64Recomp config, symbols, tools ([`recomp/README.md`](recomp/README.md)) |
| `docs/releases/` | Release notes |
| `.github/workflows/` | CI and the release workflow |
| `Makefile.pc`, `src/pc/`, `tools/pc/`, `port/`, `patches/`, `build.sh`, `docs/` | The earlier native port, no longer developed ([`docs/NATIVE_PORT.md`](docs/NATIVE_PORT.md)) |
| `archive/` | History of that port |

## License

HALBERD is licensed under the [GPL-3.0](COPYING) (GPL-3.0-or-later). The downloads include the
licenses of all bundled libraries in their `licenses/` folder.
