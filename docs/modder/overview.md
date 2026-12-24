# Overview

This page lists the types of mods HALBERD supports and which one to use for a change.

## Terms

| Term | Meaning |
| --- | --- |
| ROM | The file with the contents of the game cartridge. Users supply their own. |
| Recompilation | HALBERD translates the game's machine code from the ROM into code for the computer, function by function. It does this at every start. |
| Function | A named range of the game's machine code. HALBERD knows 6,566 of them. |
| Symbol | The name and address of a function or variable. The symbols are in `recomp/symbols`. |
| RDRAM | The 8 MB of main memory of the Nintendo 64. The game's variables are in it. |
| Overlay | A part of the game that is in RDRAM only while it is needed. Names that end in `_ovl` and a number are in an overlay. |
| MIPS | The processor type of the Nintendo 64. Mods with code are compiled for it. |
| Data folder | The folder with the user's files. See [Data folder](../player/saves.md#data-folder). |

## Mod types

| Type | Changes | Format | Page |
| --- | --- | --- | --- |
| Asset pack | Textures, pictures, models, music, sounds | Folder, `.zip` or `.rtz` | [Asset packs](asset-packs.md) |
| Lighting file | Light, water, ice and glow with path tracing | `lighting.toml` | [Lighting](lighting.md) |
| Kirby color | Colors of Kirby | A line in `colors.txt` | [Kirby Colors](../player/enhancements.md#kirby-colors) |
| Code | Values in memory | `.toml` with GameShark codes | [Codes](codes.md) |
| Mod with code | Behavior of the game | Folder or `.nrm` | [Mod format](mod-format.md), [Patches](patches.md) |
| ROM hack | Contents of the ROM | `.bps` | [ROM hacks](romhacks.md) |
| Filter | The whole picture, or each texture | `.slangp` | [Shaders](shaders.md) |

## Which type to use

| Goal | Type |
| --- | --- |
| Replace a texture, picture, song or sound | Asset pack |
| Change the look of a character | Asset pack |
| Keep a value the same, for example health | Code |
| Change a rule or movement | Mod with code |
| Add an option to the menu | Mod with code |
| Draw on the HUD | Mod with code |
| Change a level | ROM hack |
| Use an existing ROM hack | ROM hack |

HALBERD has no format of its own for custom levels.

## Limits

| Limit | Applies to |
| --- | --- |
| Online play uses only the mods that come with HALBERD. | Mods with code, ROM hacks |
| A change applies after a restart. | Mods with code, ROM hacks |
| Presets do not work on macOS. | Filters |
