# Settings

This page lists every setting in the menu with its values, default and effect.

## Open the menu

Press Esc, or Back on a controller. HALBERD saves changes when you make them. A setting with a **Restart** tag changes
after a restart, and the **Restart** button at the bottom of the menu is highlighted until then.

| Page | Contents |
| --- | --- |
| Display | The settings below |
| Audio | [Volume and output](#audio) |
| Add-Ons | [Asset packs, cheats, mods and ROM hacks](mods.md) |
| Controls | [Keyboard and controller bindings](controls.md) |
| Online | [Online play](online.md) |
| General | [Menu, data folder](#general) |

## Screen

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Fullscreen | On, Off | Off | Fills the monitor. |
| Window Size | 960 x 720, 1280 x 720, 1280 x 960, 1600 x 900, 1920 x 1080, 2560 x 1440 | 960 x 720 | Sets the size of the window. |
| Aspect Ratio | 4:3 (Original), Match the Window, 16:9, 16:10, 21:9, 32:9 | 4:3 (Original) | Sets the shape of the picture. A wider shape shows more of the level at the sides. |
| Remove Black Border | On, Off | Off | Zooms in slightly, so that the game's black frame is not visible. |
| Show FPS | On, Off | Off | Shows the pictures per second and the game's own frames per second in the top left corner. |

## Quality

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Resolution | Match the Window, 240p (Original), 480p, 720p, 960p, 1080p, 1440p, 4K (2160p) | 240p (Original) | Sets the resolution the game is drawn at. |
| Supersampling | Off, 2x, 3x, 4x | Off | Draws the game larger and scales it down. Not available with Match the Window. |
| Anti-Aliasing (MSAA) | Off, 2x, 4x, 8x | Off | Smooths the edges of 3D models. Stays off if the graphics card does not support the value. |
| Frame Rate | Original, Match the Display, 60, 90, 120, 144, 165, 240 FPS | Original | Adds pictures between the game's own. The game's speed does not change. The monitor's refresh rate is the limit. |
| Vertical Sync | On, Off | On | Shows each picture in step with the monitor, which prevents tearing. |

## Textures

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| 3D Texture Smoothing | N64 Three-Point, Bilinear, Nearest (Sharp) | N64 Three-Point | Sets how textures on 3D models are smoothed. |
| 2D Image Smoothing | Same as 3D, Nearest (Sharp), As the Game Sets | Same as 3D | Sets how the HUD, text and menus of the game are smoothed. |
| Sharp Distant Textures | On, Off | On | Keeps distant textures sharp. Off blurs them, as on the console. |
| Texture Filter | Off, xBRZ (CPU), Pixelated 1:1, Pixelated 1/2, Pixelated 1/4, ScaleFX, xBRZ 4x, xBRZ Freescale, [your own](enhancements.md#add-filters) | Off | Redraws each texture with a filter when it first appears. HALBERD keeps the result. |
| xBRZ Scale | 2x, 3x, 4x, 5x, 6x | 4x | Sets the enlargement of xBRZ (CPU). Shown only with that filter. |
| High-Resolution 2D Images | Original, Scaled Images, All | Scaled Images | Sets which 2D images use the value of Resolution. Scaled Images are those the game itself draws at another size. |

## Picture

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Screen Filter | Off, CRT Geom, CRT Lottes, LCD Grid, ScaleFX, xBRZ Freescale, [your own](enhancements.md#add-filters) | Off | Runs a filter on the whole picture. The CRT and LCD filters are made for 240p (Original). |
| Screen Scaling | Nearest, Linear, Pixel Scaling | Pixel Scaling | Sets how the picture is scaled to the window. |

| Button | Effect |
| --- | --- |
| Filters Folder | Opens the folder for your own filters. |
| Clear Filter Cache | Deletes the textures that Texture Filter has saved. |

## Effects

Effects has two groups, Post-Processing and Experimental. An effect is on only if its group is also on.

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Post-Processing | On, Off | Off | Turns the effects from Ambient Occlusion to Motion Blur on or off together. |
| Ambient Occlusion | On, Off, 1% to 100% | Off, 25% | Darkens corners and gaps. |
| Bloom | On, Off, 1% to 100% | On, 25% | Adds a glow around bright areas. |
| Bloom Threshold | 0% to 100% | 72% | Sets how bright an area must be to glow. 100% includes only areas that give off light. |
| Depth of Field | On, Off, 1% to 100% | On, 25% | Blurs what is in front of and behind the area in focus. |
| Motion Blur | On, Off, 1% to 100% | On, 10% | Blurs movement. Works only with a Frame Rate above the game's own. |
| Experimental | On, Off | Off | Turns the effects below on or off together. These effects can have visible faults. |
| Edge Bevel | On, Off, 1% to 100% | Off, 100% | Rounds off sharp edges of the scenery. |
| Bevel Width | 1% to 100% | 25% | Sets how wide the rounded edge is. |
| Mesh Blend | On, Off, 1% to 100% | Off, 100% | Fades objects into the surface they go into. |
| Blend Width | 1% to 100% | 25% | Sets how wide the fade is. |
| Path Tracing | On, Off | Off | Calculates shadows, bounced light and reflections. See [Path tracing](enhancements.md#path-tracing). |

## Advanced

These settings need a restart.

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Graphics API | Automatic, Vulkan, Direct3D 12 | Automatic | Sets how HALBERD uses the graphics card. Shown only on Windows. |
| Buffering | Double, Triple | Triple | Double has less input delay. Triple has a steadier frame rate. |
| Color Precision | Automatic, Standard, High Precision | Automatic | Sets the precision of the colors HALBERD calculates with. |

## Audio

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Master Volume | 0% to 100% | 100% | Sets the volume of all sound. |
| Music | 0% to 100% | 100% | Sets the volume of the music. |
| Sound Effects | 0% to 100% | 100% | Sets the volume of the sound effects. |
| Output Device | System Default and the connected devices | System Default | Sets where the sound plays. While the device is not connected, the system default plays. |
| Sound Mode | Stereo, Mono | Stereo | Changes the Sound setting of the game, which is part of the save file. Not available while the game is shared online. |

## General

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| Menu Opacity | 25% to 100% | 75% | Sets how solid the menu's background is. |
| Menu Pauses Game | On, Off | Off | Pauses the game while the menu is open. |
| Menu Scale | 50% to 150% | 90% | Sets the size of the menu's text and buttons. |
| Menu Window Size | 50% to 150% | 125% | Sets the size of the menu. |
| Portable Mode | On, Off | Off | Keeps your files next to the program. See [Portable Mode](saves.md#portable-mode). Needs a restart. |

| Button | Effect |
| --- | --- |
| Open Crash Report | Opens the report of the last crash. |
| Open Log | Opens the log. |
| Open the Data Folder | Opens the [data folder](saves.md#data-folder). |
| Licenses | Opens the licenses of the software in HALBERD. |
| Reset All Settings | Restores the defaults of all settings. Keeps saves, mods, cheats, and the menu, fullscreen and quit keys. |

## Settings file

All settings are in `settings.toml` in the [data folder](saves.md#data-folder). A comment in the file describes each
one.

1. Close HALBERD.
2. Open `settings.toml` in a text editor.
3. Change the value and save the file.
4. Start HALBERD.

HALBERD uses the default for a value it cannot read and names it in the log.

These settings are only in the file:

| Section | Setting | Values | Default | Effect |
| --- | --- | --- | --- | --- |
| `[graphics]` | `resolution_scale` | 1.0 to 32.0 | 2.0 | Multiplies 240 lines, with `resolution = "manual"`. |
| `[graphics]` | `supersampling` | 1 to 8 | 1 | The menu goes up to 4. |
| `[graphics]` | `aspect_ratio_target` | A number or `"W:H"` | `"16:9"` | Sets the shape, with `aspect_ratio = "manual"`. |
| `[graphics]` | `refresh_rate_target` | 10 to 1000 | 60 | Sets the frame rate, with `refresh_rate = "manual"`. |
| `[input]` | `connected_ports` | `"auto"`, 1 to 4 | `"auto"` | Sets how many controller ports the game sees as connected. |
| `[controller]` | `axis_threshold` | 0.1 to 1.0 | 0.5 | Sets how far a trigger or stick must move to count as a pressed button. |
| `[hotkeys]` | `fullscreen` | Key names | `["F11", "Alt+Return"]` | Turns fullscreen on or off. |
| `[hotkeys]` | `quit` | Key names | `["Ctrl+Q"]` | Closes HALBERD. |
