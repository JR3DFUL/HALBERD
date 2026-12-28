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

<table>
  <tr>
    <td width="50%"><a href="assets/screenshots/piggyback-mine-cart.jpg"><img alt="Four Kirbys riding on each other in a mine cart, among glowing crystals" src="assets/screenshots/piggyback-mine-cart.jpg"></a></td>
    <td width="50%"><a href="assets/screenshots/kirby-forest.jpg"><img alt="Kirby walking through an autumn forest" src="assets/screenshots/kirby-forest.jpg"></a></td>
  </tr>
  <tr>
    <td width="50%"><a href="assets/screenshots/abilities-water.jpg"><img alt="Four Kirbys using their abilities by reflecting water" src="assets/screenshots/abilities-water.jpg"></a></td>
    <td width="50%"><a href="assets/screenshots/piggyback-beach.jpg"><img alt="A Kirby flying over the beach with two others on its head" src="assets/screenshots/piggyback-beach.jpg"></a></td>
  </tr>
</table>

<p align="center">Up to 4 Player Co-Op, with path tracing, bloom, depth of field and motion blur.</p>

> [!IMPORTANT]
> HALBERD does not include the game. You need a legal dump of **Kirby 64: The Crystal Shards
> (USA)** from a cartridge you own. HALBERD is an unofficial fan project and is not affiliated with
> or endorsed by Nintendo or HAL Laboratory. Kirby is a trademark of Nintendo and HAL Laboratory.

## Download

<a href="https://recomplauncher.com"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></a>

Or download it from the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest). On Windows, `HALBERD-v…-Setup.exe`
installs it, and updates it from the Start Menu.

The [documentation](docs/README.md) has pages for players ([install](docs/player/install.md),
[controls](docs/player/controls.md), [settings](docs/player/settings.md), [mods](docs/player/mods.md),
[troubleshooting](docs/player/troubleshooting.md)) and for [modders](docs/modder/overview.md).

## Getting started

Start HALBERD and select your ROM. Only the USA version is supported, as a `.z64`, `.v64` or `.n64`
file, or a `.zip` containing one. [Install](docs/player/install.md#supported-rom) has its size and checksums.

## Controls

On a keyboard, walk with the arrow keys, jump with X, inhale with C, and pause with Enter. On a controller, use the
D-pad or left stick, A, X and Start. Esc, or Back on a controller, opens the menu.

[Controls](docs/player/controls.md) lists all buttons and how to change them.

## Features

- **Graphics:** resolution scaling, supersampling, MSAA, widescreen, frame rates above 30
  (interpolated), texture filtering, FPS counter, 2D texture filters (xBRZ, ScaleFX) and
  screen filters (CRT, LCD, ScaleFX, xBRZ) from RetroArch slang presets. **Filters Folder**
  in Esc > Display opens them; add your own to its `texture` and `screen` folders.
- **Effects:** ambient occlusion, bloom, depth of field, and motion blur.
- **Edge Bevel and Mesh Blend (experimental):** soft edges, and objects that blend into the surface they touch.
- **Path tracing (experimental):** sun and sky shadows, bounced light, light from stars, flames, lava and
  lamps, and reflections on water, ice and crystals, on any GPU.
- **Japanese version:** its title, text, HUD and rice ball in the USA game, from your own
  Japanese ROM (Esc > Add-Ons > Asset Packs).
- **Mods:** Back to Main Menu, Boss Battles Mode Extended, Co-Op, HUD Tweaks, Kirby Colors and
  Kirby Tweaks are included; add others to the `mods` folder ([making one](docs/modder/setup.md)).
- **ROM hacks:** put a `.bps` patch for the USA version in the `romhacks` folder. Each has its own save.
- **Asset packs:** textures, pictures, models, music, sounds, and lighting for path tracing; switch
  them on and put them in order in Esc > Add-Ons. **Dump Assets** there saves the game's own, to
  [make a pack](docs/modder/asset-packs.md) from.
- **Cheats:** infinite health, lives and flight, any power, all stages and more; or paste
  GameShark codes for the USA version in Esc > Add-Ons.
- **Online (highly experimental):** Co-Op over the internet with a room code. See [below](#online-highly-experimental).
- **Audio and controls:** volume of music and sound effects, output device; keyboard and controller switched on for each player, button remapping
  with pictures of the keys and of Xbox, PlayStation and Switch buttons, stick deadzone, rumble.
- **General:** portable mode, and an option to pause the game while the menu is open.
- **RecompLauncher support:** setup, settings on the game page, save backups, logs in crash
  reports, fullscreen in Big Picture mode, and
  [Recomp Achievements](https://github.com/elripalda/RecompAchievements) (once a list for Kirby 64
  exists).

Some settings need a restart.

## Co-op (experimental)

Up to four players on one computer. Turn it on in Esc > Add-Ons > Mods, then press Start on another controller in a
level. It is experimental and has known bugs. [Co-op](docs/player/co-op.md) has the rules and options.

## Online (highly experimental)

Co-op over the internet with a room code, for up to 16 players. It has had little testing outside one PC: expect
bugs, players out of step and lost connections. [Online](docs/player/online.md) has the steps and settings.

## Saves

Saves, settings and the log are in the data folder: Esc > General > Open the Data Folder.
[Saves](docs/player/saves.md) has its location, backups and Portable Mode.

## Compatibility

Tested on Linux with the USA dump: all stages, bosses, cutscenes and minigames, and both endings,
run without crashes ([Status](docs/status.md#testing)). Windows and macOS builds are
tested in CI, and the game has been played on Windows. Reports from other hardware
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
platforms". Or run `Play HALBERD.bat` (Windows), `Play HALBERD.command` (macOS) or
`play-halberd.sh` (Linux), which install the build tools (after asking), build and start HALBERD.

## Contributing

This project exists to preserve Kirby 64 and open it up for the larger Kirby fanbase to enjoy and
build on. Bug reports and pull requests are welcome. Do not add ROMs, saves, extracted assets or
anything generated from the ROM.

Claude (ew) was used as a tool to bring the project to where it is today, but contributions from
people passionate about this game are always welcome, and will always be valued over those from AI.

Report HALBERD issues here, not to N64Recomp, N64ModernRuntime, RT64 or Zelda64Recomp. HALBERD is not
affiliated with those projects or with any other Kirby 64 recompilation/decompilation efforts.

## License

HALBERD is licensed under the [GPL-3.0](COPYING) (GPL-3.0-or-later). The downloads include the
licenses of all bundled libraries in their `licenses/` folder.
