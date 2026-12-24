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

Or download it from the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest).

The [player guide](docs/guide.md) covers installing, settings and problems, and the [modding
guide](docs/modding.md) covers making asset packs, cheats, ROM hacks and mods.

## Getting started

Start HALBERD and select your ROM. Only the USA version is supported, as a `.z64`, `.v64` or `.n64`
file, or a `.zip` containing one. Other versions are rejected.

| Version | Game code | Size (.z64)      | CRC32 (.z64) | SHA-1                                      |
| ------- | --------- | ---------------- | ------------ | ------------------------------------------ |
| USA     | `NK4E`    | 33,554,432 bytes | `20a1c120`   | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

## Controls

| Button        | Keyboard         | Controller       |
| ------------- | ---------------- | ---------------- |
| D-pad         | Arrow keys       | D-pad            |
| Control stick | W A S D          | Left stick       |
| A             | X                | A                |
| B             | C                | X                |
| Z             | Z                | Either trigger   |
| L / R         | A / S            | Shoulder buttons |
| C buttons     | I J K L          | Right stick      |
| Start         | Enter            | Start            |
| Settings menu | Esc              | Back             |
| Fullscreen    | F11 or Alt+Enter |                  |
| Quit          | Ctrl+Q           |                  |

Esc > Controls has a page for each of the four players: keyboard or controller, and their own buttons.

## Features

- **Graphics:** resolution scaling, supersampling, MSAA, widescreen, frame rates above 30
  (interpolated), texture filtering, FPS counter, 2D texture filters (xBRZ, ScaleFX) and
  screen filters (CRT, LCD, ScaleFX, xBRZ) from RetroArch slang presets. **Filters Folder**
  in Esc > Graphics opens them; add your own to its `texture` and `screen` folders.
- **Effects:** ambient occlusion, bloom, depth of field, and motion blur.
- **Path tracing (experimental):** sun and sky shadows, bounced light, light from stars, flames, lava and
  lamps, and reflections on water, ice and crystals, on any GPU.
- **Japanese version:** its title, text, HUD and rice ball in the USA game, from your own
  Japanese ROM (Esc > Add-Ons > Asset Packs).
- **Mods:** Back to Main Menu, Boss Battles Mode Extended, Co-Op, Crystal Tracker, Kirby Colors and
  Kirby Tweaks are included; add others to the `mods` folder ([making one](docs/modding.md#mods-with-code)).
- **ROM hacks:** put a `.bps` patch for the USA version in the `romhacks` folder. Each has its own save.
- **Asset packs:** textures, pictures, models, music, sounds, and lighting for path tracing; switch
  them on and put them in order in Esc > Add-Ons. **Dump Assets** there saves the game's own, to
  [make a pack](docs/modding.md#asset-packs) from.
- **Cheats:** infinite health, lives and flight, any power, all stages and more; or paste
  GameShark codes for the USA version in Esc > Add-Ons.
- **Online (highly experimental):** Co-Op over the internet with a room code. See [below](#online-highly-experimental).
- **Audio and controls:** volume; keyboard and controller switched on for each player, button remapping
  with pictures of the keys and of Xbox, PlayStation and Switch buttons, stick deadzone, rumble.
- **General:** portable mode, and an option to pause the game while the menu is open.
- **RecompLauncher support:** setup, settings on the game page, save backups, logs in crash
  reports, fullscreen in Big Picture mode, and
  [Recomp Achievements](https://github.com/elripalda/RecompAchievements) (once a list for Kirby 64
  exists).

Some settings need a restart.

## Co-op (experimental)

> [!WARNING]
> Co-op is experimental and has known bugs. To report one, include the level, what happened, and
> `halberd.log` from the data folder.

Enable it in Esc > Add-Ons > Mods.

- 1 to 4 players, each with its own colour and HUD section.
- Press START on a controller to join. Hold START for 2 seconds to leave; you keep
  your health for when you come back. Unplugging the controller can do the same (an option,
  off by default).
- Each player joins with full health. Going down costs a life; with none left, you come back
  with half health. This can be turned off.
- The level ends only when all players are down.
- Shared camera. Players who fall behind or into a pit fly back to the group.
- Jump on another player to ride on their head. Stacks of riders go through doors together.
- After eating food, touch another player to share health.
- Players can inhale and spit each other, and combine ability stars.
- Everyone can ride King Dedede and Waddle Dee's vehicles.
- Boss Battles works in co-op. A player who goes down is out for the rest of the run, comes back at the
  next boss, or takes the others along (an option).
- Settings: Boss Battles Mode, Boss Health, Deaths Use Lives, Friendly Fire, Leave When Unplugged, Piggyback
  Flight Exhaustion, and what swallowing another Kirby costs it and gives you (health, ability, both or nothing).

Known issues: little testing with more than two controllers, and some boss and helper scenes were
only partly tested.

## Online (highly experimental)

> [!WARNING]
> Online is highly experimental, and has had little testing outside one PC. Expect bugs, players out of
> step and lost connections. To report one, include the level, what happened, and `halberd.log` of every PC.

Play over the internet, with players on one PC and on others in any mix. Everyone needs the same
version of HALBERD and their own ROM.

1. The host opens Esc > Online, picks **Host a Room** and sends the room code to friends. The code
   contains the host's internet address, so give it only to people you know.
2. The others paste the code and pick **Join**.
3. The host picks **Start**. HALBERD restarts for everyone, in the same game.

- The host's save, mods, options and cheats are used, and progress is saved on the host's PC only. Your
  own save stays as it is. Everyone brings their own Kirby color (Kirby Colors).
- **HUD** (the host's, chosen before the start):
  - *Own* (default): each PC has its own camera and HUD, with up to four players on it. Up to 16 players in all.
  - *Shared*: one camera and HUD for everyone, as in co-op on one PC. Up to four players in all.
- **Player Bounds** (the host's, with *Own*) sets how far apart players can be:
  - *Room* (default): everyone can roam the room. Entering the next one brings everyone.
  - *Stage*: everyone can roam the stage. Finishing it brings everyone.
  - *Planet*: everyone can roam to any stage on the planet the host is on.
  - *Free Roam*: everyone can go anywhere.
- Players in the same room share its enemies, items, bosses, breakable blocks and moving platforms, and
  can hit, inhale and ride each other.
  With *Own*, enemies and bosses do the same on every PC, and go for players on any of them. They can
  be a moment apart.
- Boss Battles work with both. With *Own*, everyone starts them on their own PC and fights the same boss
  together. The bonus games for four are for *Shared*.
- The host can change Player Bounds, mods, their options and cheats while playing; they change for everyone.
  Those marked *Start Again* wait for that. For the others Esc > Add-Ons is off while playing.
- Only the mods that come with HALBERD work online, and no ROM hacks.
- While playing, **START** on one more controller joins if there is a free place. Unplugging it
  leaves; with *Shared* the place is free again after half a minute.
- With *Own*, others can join (or come back) while you play. With *Shared*, they wait for the host's **Start Again**.
- HALBERD connects straight to the host's PC. If a player gets no answer, a guest code shows up on their
  screen: the host enters it under **Guest Code** and picks **Let In**. If that does not help, forward UDP
  port 26464 to the host's PC, and allow HALBERD in the firewall.

## Saves

Saves, `settings.toml` and `halberd.log` are stored in the data folder:

| System         | Data folder                                    |
| -------------- | ---------------------------------------------- |
| Windows        | `%APPDATA%\halberd-recomp\`                    |
| Linux          | `~/.local/share/halberd-recomp/`               |
| macOS          | `~/Library/Application Support/halberd-recomp/` |
| RecompLauncher | `recompdata` in the game's folder              |

For portable mode, turn on Esc > General > Portable Mode, or create an empty file named `portable.txt` next to the program (the `.exe`, the
AppImage or `HALBERD.app`). HALBERD then keeps everything in a `halberd-data` folder beside it.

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
