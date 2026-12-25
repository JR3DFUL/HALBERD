# Troubleshooting

This page lists problems with their cause and fix, and what to include in a bug report.

## Start

| Problem | Cause | Fix |
| --- | --- | --- |
| HALBERD rejects the ROM. | The ROM is not the USA version, or it is changed. | Compare it with the [supported ROM](install.md#supported-rom). For a ROM hack, use the unchanged ROM and [install the `.bps` file](mods.md#install). |
| HALBERD closes at the start. | The graphics driver does not work with the graphics API. | Update the graphics driver. On Windows, also [change the graphics API](#change-the-graphics-api-without-the-menu). |
| HALBERD closes at the start after a change to the settings. | A setting does not work on your computer. | Close HALBERD, rename `settings.toml` in the [data folder](saves.md#data-folder), and start again. Your save stays. |

## Picture and speed

| Problem | Cause | Fix |
| --- | --- | --- |
| The game is slow. | The graphics card cannot draw the picture in time. | Turn off Experimental, then Post-Processing, then Supersampling. Then lower Resolution. |
| The picture is black or has wrong colors. | A filter or asset pack does not work. | Turn off Screen Filter, Texture Filter and the asset packs. |
| The picture looks stretched or cut off with a filter. | The filter is made for another resolution. | Set Resolution to 240p (Original), or select another filter. |
| Motion Blur has no effect. | The frame rate is not above the game's own. | Set Frame Rate to a higher value. |
| A filter is off after a restart. | HALBERD closed unexpectedly while the filter started. | Update the graphics driver, then turn the filter on again. |

## Controls

| Problem | Cause | Fix |
| --- | --- | --- |
| Kirby moves without input. | The stick of the controller is not centered. | Raise [Stick Deadzone](controls.md#controller-settings). |
| The controller does nothing. | The player does not use a controller. | Turn on **Controller** on the [player's page](controls.md#choose-a-keyboard-or-controller). |
| HALBERD does not recognize the controller. | It has no mapping for it. | [Add a mapping](controls.md#controllers-that-are-not-recognized). |

## Mods, cheats and saves

| Problem | Cause | Fix |
| --- | --- | --- |
| A change has no effect. | It needs a restart. | Select **Restart** in the menu. |
| A mod is off after a restart. | HALBERD cannot load it. | Read the reason under its name in **Add-Ons** > **Mods**. |
| A ROM hack does not start. | The patch is for another ROM. | Read the reason under its name in **Add-Ons** > **ROM Hacks**. |
| A ROM hack has no progress. | Each ROM hack has its own save. | See [Save location](saves.md#save-location). |
| A cheat changed the save. | The cheat has the tag Changes Your Save. | [Restore the copy](saves.md#copy-before-cheats). |

## Online

| Problem | Fix |
| --- | --- |
| A player cannot join. | See [If a player cannot connect](online.md#if-a-player-cannot-connect). |
| The mods or ROM hacks of a player are off. | Online uses only the [included mods](enhancements.md#included-mods). |

## Change the graphics API without the menu

This applies to Windows.

1. Close HALBERD.
2. Open `settings.toml` in the [data folder](saves.md#data-folder).
3. Change `api = "auto"` to `api = "vulkan"` or `api = "d3d12"`.
4. Save the file and start HALBERD.

## Report a bug

1. Copy `halberd.log` and `crash-report.txt` from the data folder before you start HALBERD again.
2. [Open an issue](https://github.com/JR3DFUL/HALBERD/issues).
3. Describe what happened and name the level.
4. Name your version of HALBERD, your system and your graphics card.
5. Name the mods, cheats, asset packs and filters that are on.
6. Attach the two files. For online play, attach the files of every computer.

Do not attach your ROM.
