# Player guide

- [Installing](#installing)
- [The first start](#the-first-start)
- [The menu](#the-menu)
- [Graphics settings](#graphics-settings)
- [Controls](#controls)
- [Add-ons](#add-ons)
- [Your files](#your-files)
- [Updating](#updating)
- [Problems](#problems)

## Installing

You need a legal dump of Kirby 64: The Crystal Shards (USA) and a graphics card with Vulkan, Direct3D 12
(Windows) or Metal (macOS).

[RecompLauncher](https://recomplauncher.com) installs and updates HALBERD for you. Or get it from the
[Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest):

| System | Download | To start |
| --- | --- | --- |
| Windows | `Windows-x64.zip` | Unzip all of it and open `halberd-recomp.exe`. |
| Linux | `Linux-x64.AppImage` | Make it executable (`chmod +x`) and open it. |
| Linux | `Linux-x64.tar.xz` | Unpack it and run `halberd-recomp`. |
| macOS | `macOS-arm64.zip` | Unzip it and open `HALBERD.app`. Not every release has one. |

Don't start it from inside the zip: it needs the files next to it.

HALBERD isn't signed, so Windows or macOS may warn you the first time. Only go on if you got it from the
Releases page or RecompLauncher.

## The first start

1. HALBERD asks for your ROM: a `.z64`, `.v64` or `.n64` file, or a `.zip` with one in it.
2. It checks that it is the USA version, and keeps a copy in its data folder, so it only asks once.
3. It prepares the game from your ROM each time it starts. That takes a moment.

## The menu

**Esc**, or **Back** on a controller, opens it at any time. Changes are saved, and most apply at once. Those
marked with a restart need one: **Restart** at the bottom lights up.

| Page | |
| --- | --- |
| **Graphics** | Picture, quality, filters and effects |
| **Add-Ons** | Asset Packs, Cheats, Mods and ROM Hacks |
| **Controls** | Keyboard or controller for each of the four players, and their buttons |
| **Online** | Co-Op over the internet |
| **General** | Volume, the menu itself, Portable Mode, the log and crash report, Reset All Settings |

## Graphics settings

**To make it look sharper**, set **Resolution** to *Match the Window*. **To make it smoother**, set **Frame
Rate** to *Match the Display*. **For widescreen**, set **Aspect Ratio** to *Match the Window*.
**To play it as on the console**, leave them as they are.

| Setting | |
| --- | --- |
| **Aspect Ratio** | *4:3 (Original)*, or wider: more of the level is shown at the sides. |
| **Remove Black Border** | Zooms in slightly to hide the game's black frame. |
| **Resolution** | How finely the game is drawn. *240p (Original)* is the console's. |
| **Supersampling** | Draws larger and scales down, for smooth edges. Heavy. Not with *Match the Window*. |
| **Anti-Aliasing (MSAA)** | Smooths the edges of models. Lighter than supersampling. |
| **Frame Rate** | Above *Original*, HALBERD draws the pictures in between. The game's speed stays the same. |
| **Vertical Sync** | No tearing. |
| **3D Texture Smoothing** | *N64 Three-Point* is the console's look. |
| **2D Image Smoothing** | The same for the HUD, text and menus. |
| **Sharp Distant Textures** | Keeps textures clear far away. The console blurs them. |
| **Texture Filter** | Redraws each texture larger, e.g. with xBRZ. Saved, so it is only slow the first time. |
| **High-Resolution 2D Images** | Which flat pictures are drawn at the full resolution. |
| **Screen Filter** | A filter over the whole picture, such as a CRT. The CRT and LCD ones look best at *240p (Original)*. |
| **Screen Scaling** | How the picture is fitted to the window. |
| **All Effects** | Turns the effects below on or off together. |
| **Ambient Occlusion** | Soft shadows in corners. |
| **Bloom** | Bright things glow. **Bloom Threshold**: how bright they have to be. |
| **Depth of Field** | Blurs what is far from Kirby. |
| **Motion Blur** | Needs a frame rate above the game's own. |
| **Path Tracing (Experimental)** | Real shadows, bounced light and reflections. Needs a strong graphics card. |
| **Graphics API** | Windows only. If the picture is wrong or HALBERD closes, try the other one. |
| **Buffering** | *Triple* is smoother, *Double* reacts sooner. |

### More filters

Screen and texture filters are RetroArch `slang` presets (`.slangp`). Old `.glslp` ones don't work, and no
filter preset works on macOS.

To add some, open **Filters Folder** and put them in `screen` or `texture`, with the shaders they use. For
[libretro's collection](https://github.com/libretro/slang-shaders), copy the folders you want, and its
`include` folder, into `screen`. All of it works too, but makes a list of over 2,000. The list shows
yours with a `*` the next time you open it.

## Controls

The standard buttons are in the [README](../README.md#controls). On **Controls**, each player has a page:

- Pick keyboard, controller, both or off.
- Select a button's key to change it. **+** adds a second one. Right-click or Backspace empties it.
- **Gamepad** chooses which controller the player uses, if there are several.
- **Stick Deadzone**: raise it if Kirby moves without you touching the stick.

If your controller isn't recognized, put a `gamecontrollerdb.txt` with its mapping in the data folder.

## Add-ons

| | Put it in | |
| --- | --- | --- |
| Asset pack: textures, models, music, sounds | `asset_packs` | A folder, `.zip` or `.rtz` |
| Cheat | `cheats`, or **Add a Code** | GameShark codes for the USA version |
| Mod | `mods` | A folder or `.nrm` |
| ROM hack | `romhacks` | A `.bps` patch for the USA version |

Each page has a button that opens its folder. Turn things on in the menu afterwards.

- Mods with code and ROM hacks need a restart.
- A ROM hack has its own save, and only one can be on. Your ROM isn't changed.
- Some cheats are marked **Changes Your Save**. [Copy your save](#your-files) before you use them.
- With RecompLauncher, you can't earn achievements while a cheat is on.
- **Japanese Version** (Asset Packs) uses the title, text, HUD and rice ball of the Japanese game. It needs
  your own ROM of it.

These mods come with HALBERD:

| Mod | |
| --- | --- |
| **Back to Main Menu** | B on the planet select goes back to the file select. |
| **Boss Battles Mode Extended** | More bosses, the room guarders, and a random order in Boss Battles. |
| **Co-Op (Experimental)** | Up to four Kirbys. [More](../README.md#co-op-experimental) |
| **Crystal Tracker** | Shows the level's crystal shards on the HUD. |
| **Kirby Colors** | A color for each player. |
| **Kirby Tweaks** | Kirby's speed and maximum health. |

## Your files

Everything is in the data folder. **Open the Data Folder** on the General page opens it.

| System | Data folder |
| --- | --- |
| Windows | `%APPDATA%\halberd-recomp\` |
| Linux | `~/.local/share/halberd-recomp/` |
| macOS | `~/Library/Application Support/halberd-recomp/` |
| RecompLauncher | `recompdata` in the game's folder |
| Portable Mode | `halberd-data` next to the program |

| In it | |
| --- | --- |
| `saves/kirby64.n64.us.1.0.bin` | Your save. A ROM hack's is in a folder of its own in `saves`. |
| `settings.toml` | All settings, each explained. Edit it only while HALBERD is closed. |
| `halberd.log`, `crash-report.txt` | What HALBERD did last, and what happened in a crash |
| `cache` | Can be deleted. It is made again. |

**To back up your save**, close HALBERD and copy the `saves` folder. To put it back, copy it into the data folder.

**Portable Mode** (General) keeps everything next to the program, for example on a USB stick.

## Updating

RecompLauncher updates HALBERD itself. Otherwise, unzip the new version into a new folder and delete the old
one. Your saves and settings are in the data folder and stay. With Portable Mode, move `halberd-data` and
`portable.txt` over.

## Problems

| Problem | Try |
| --- | --- |
| My ROM is rejected | It has to be the USA version, without changes. The README has its [checksum](../README.md#getting-started). For a ROM hack, use your clean ROM and put the `.bps` in `romhacks`. |
| It closes at the start | Update the graphics driver. If you can still open the menu, switch **Graphics API**. Otherwise set `api` in `settings.toml` to `"vulkan"` or `"d3d12"`. |
| It is slow | Turn off Path Tracing and the other effects, then Supersampling, then lower the Resolution. |
| The screen is black or the colors are wrong | Turn off **Screen Filter** and asset packs. |
| A filter turned itself off | HALBERD closed while it was on, so it was switched off to be safe. Choose it again to retry. |
| A mod turned itself off | The reason is under its name on the Mods page. |
| Kirby moves by himself | Raise **Stick Deadzone**. |
| A setting did nothing | See if **Restart** is lit. |
| Nothing helps | **Reset All Settings** on the General page. Or close HALBERD and rename `settings.toml`. Your save stays. |
| Online: no connection | See [Online](../README.md#online-highly-experimental): guest codes and the port to forward. |

### Reporting a bug

[Open an issue](https://github.com/JR3DFUL/HALBERD/issues) with:

- what happened, and in which level
- your system and graphics card
- `halberd.log`, and `crash-report.txt` if there is one (**Open Log** and **Open Crash Report** on the General
  page). Copy them before you start HALBERD again.
- which mods, cheats and packs were on

Don't attach your ROM.
