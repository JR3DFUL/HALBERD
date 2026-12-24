# Mods

This page covers how to install, turn on, order and remove asset packs, cheats, mods and ROM hacks.

## Types

| Type | What it changes | File | Folder |
| --- | --- | --- | --- |
| Asset pack | Textures, pictures, models, music, sounds, lighting | A folder, `.zip` or `.rtz` | `asset_packs` |
| Cheat | Values in the running game | `.toml` | `cheats` |
| Mod | The game's behavior | A folder or `.nrm` | `mods` |
| ROM hack | The game's levels, text or data | `.bps` for the USA ROM | `romhacks` |

The folders are in the [data folder](saves.md#data-folder). Each page under **Add-Ons** has a button that opens its folder.

Mods run code on your computer. Install only those you trust.

## Install

1. Open **Add-Ons** in the menu and select the page of the type.
2. Select the button that opens the folder: **Packs Folder**, **Cheats Folder**, **Mods Folder** or
   **ROM Hacks Folder**.
3. Copy the file or folder into it.
4. For a cheat file, a mod or a ROM hack, restart HALBERD. The menu shows it after the restart.
5. Turn it on in the menu.
6. If it has a **Restart** tag, select **Restart**.

| Type | When a change applies |
| --- | --- |
| Asset pack | At once. Models change in the next level. |
| Cheat | At once. Cheats with a **Restart** tag need a restart. |
| Mod | After a restart. The [included mods](enhancements.md#included-mods) change at once. |
| ROM hack | After a restart. |

## Mod options

1. Select the row of the mod to show its options.
2. Change an option.

HALBERD saves the options in the `mod_config` folder of the data folder.

## Order

The order matters when two asset packs or two mods change the same thing.

1. Turn on the asset packs or mods.
2. Select the arrows next to **Order** or **Load Order**.

If two asset packs change the same file, HALBERD uses the upper one. If two mods replace the same function of the game,
HALBERD turns one off and shows the reason under its name.

## ROM hacks

- Only one ROM hack can be on.
- Each ROM hack has its own save.
- Your ROM file does not change.
- ROM hacks are off during [online play](online.md).

ROM hack support is **Partial**. Code that a ROM hack adds in new places of the ROM does not always run.

## Cheats

To add a GameShark code:

1. Open **Add-Ons** > **Cheats** and select **Add a Code**.
2. Enter a name.
3. Enter or paste the code. It must be for the USA version.
4. Select **Add**.

| Tag | Meaning |
| --- | --- |
| Changes Your Save | The cheat writes to your save. HALBERD makes [one copy](saves.md#copy-before-cheats) of the save first. |
| Uses Buttons | The cheat reacts to controller buttons. |
| Restart | The cheat changes after a restart. |

If you start HALBERD from RecompLauncher, you cannot earn achievements while a cheat is on. Mods do not affect achievements.

These cheats come with HALBERD:

| Cheat | Cheats in the group |
| --- | --- |
| 100-Yard Hop | All Levels, time 0 for each player |
| All Enemy Cards | |
| All Movies | |
| All Stages | |
| Always Have a Power | Power to have |
| Bumper Crop Bump | All Levels, lots of fruit or no fruit for each player |
| Checkerboard Chase | All Levels, Time 0, infinite falls or one fall for each player |
| Crystals | All crystals, those of one world, or those of one stage |
| Infinite Flight | |
| Infinite Health | |
| Infinite Lives | |
| Max Stars (Hold L + R) | |
| Save Files | Files 1 to 3 at 100% |
| Show a Power Symbol | Symbol to show |
| Skip Demo | |

## Remove

1. Turn it off in the menu.
2. Restart HALBERD if it has a **Restart** tag.
3. Delete its file or folder.

HALBERD puts the included mods back when it starts. Turn them off instead. The save of a ROM hack stays in the `saves` folder.
