# Status

This page lists partial features, the last test, planned features and known issues.

## Partial features

| Feature | Limits | Page |
| --- | --- | --- |
| Co-op | Little testing with more than two controllers. | [Co-op](player/co-op.md) |
| Online | Little testing outside one computer. Players can lose the connection or see different things. No ROM hacks and no mods other than the included ones. | [Online](player/online.md) |
| Path tracing | The speed and the stability of the light are not fully tested on real graphics cards. | [Path tracing](player/enhancements.md#path-tracing) |
| Edge Bevel and Mesh Blend | They can have visible faults. | [Effects](player/settings.md#effects) |
| macOS | No filter presets. Not every release has a macOS download. No reports from players yet. Intel Macs are not supported. | [Install](player/install.md) |
| ROM hacks | Machine code in new places of the ROM does not always run. | [ROM hacks](modder/romhacks.md) |
| RecompLauncher achievements | HALBERD supports them, but no list of achievements exists for the game. | |

## Testing

A script played all 205 parts of the released v0.3.11 on Linux on December 31, 2026: every stage and room, the bosses, the
menus, the minigames, the cutscenes and both endings. All parts passed, without a crash or a freeze.

The run used the default settings, one player and no graphics card. It does not cover co-op, online, mods, effects,
Windows or macOS. It does not finish stages or beat bosses.

## Planned features

- Custom levels
- ROM hacks and other players' mods in online play
- More types of mod options in the menu

## Known issues

### Co-op

These parts are not fully tested:

- Zero-Two: a player who joins during the fight, and a win with three or four players
- Boss Battles with two to four players from start to end
- The fights that Include Room Guarders adds to Boss Battles Mode Extended
- King Dedede's ride with two or more players

### Online

- Enemies and other players can be in a different place for a moment on each computer.
- Spitting and food between computers are not fully tested.

### HUD Tweaks

- With the HUD off, smaller or at the top, some rooms show a black edge at the bottom of the picture. The game has no
  scenery there. An example is stage 5-1 with the snowman.

### Reports

Known bugs are in the [issues](https://github.com/JR3DFUL/HALBERD/issues). [Report a
bug](player/troubleshooting.md#report-a-bug) explains how to add one.
