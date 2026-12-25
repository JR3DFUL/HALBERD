# Enhancements

This page lists the changes from the original game and how to turn each one on or off.

## Display and sound

| Change | Where in the menu | Original value |
| --- | --- | --- |
| Higher resolution | Display > Resolution | 240p (Original) |
| Widescreen | Display > Aspect Ratio | 4:3 (Original) |
| Higher frame rate | Display > Frame Rate | Original |
| No black frame | Display > Remove Black Border | Off |
| Sharp distant textures | Display > Sharp Distant Textures | Off |
| Texture and screen filters | Display > Texture Filter, Screen Filter | Off |
| Effects | Display > Post-Processing, Experimental | Off |

[Settings](settings.md) lists the values of each setting. Sharp Distant Textures is on by default. The other changes are
off by default.

## Path tracing

**Partial.** Path tracing calculates shadows of the sun and sky, bounced light, light from stars, flames, lava and lamps,
and reflections on water, ice and crystals. It works on any supported graphics card and needs much more graphics
performance than the other effects.

1. Open **Display**.
2. Turn on **Experimental** in **Effects**.
3. Turn on **Path Tracing**.

## Add filters

Texture Filter and Screen Filter also use RetroArch `slang` presets, which are files that end in `.slangp`. Presets that
end in `.glslp` or `.cgp` do not work. Presets do not work on macOS.

1. Open **Display** and select **Filters Folder**.
2. Copy texture filters into the `texture` folder, and screen filters into the `screen` folder. Copy the shader files
   the preset uses as well, and keep their folder structure.
3. Open the Texture Filter or Screen Filter list in the menu.

Your presets have a `*` after their name. For presets from
[libretro's collection](https://github.com/libretro/slang-shaders), also copy its `include` folder.

If HALBERD closes unexpectedly while a preset starts, it turns the preset off at the next start.

## Japanese Version

Japanese Version replaces parts of the USA game with those of the Japanese game. You must supply your own Japanese ROM
of the game. HALBERD does not include it.

1. Open **Add-Ons** > **Asset Packs**.
2. Select the **Japanese Version** row to show its options.
3. Select **Choose...** and select your Japanese ROM.
4. Turn on **Japanese Version**.

| Option | Effect |
| --- | --- |
| HUD Style 4 | Uses the Japanese game's HUD. |
| Rice Ball Replaces Sandwich | Uses the rice ball in place of the sandwich. Applies from the next level. |
| Text | Uses the Japanese text. |
| Title | Uses the Japanese title. |

The staff list stays in English.

## Included mods

These mods come with HALBERD. Turn them on in **Add-Ons** > **Mods**. They change while the game runs, without a restart.
Select a mod's row to show its options.

### Back to Main Menu

Pressing B on the planet select goes back to the file select. It has no options.

### Boss Battles Mode Extended

Adds bosses to the Boss Battles.

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| Include Adeleine | On, Off | On | Adds the fight from stage 1-2. |
| Include King Dedede | On, Off | On | Adds the fight from stage 1-3. |
| Include Room Guarders | On, Off | On | Adds fifteen large enemies that guard a room in the levels. |
| Include Waddle Doo | On, Off | On | Adds the fight from stage 1-1. |
| Random Order | On, Off | Off | Shuffles all bosses for every run. |

### Co-Op

See [Co-op](co-op.md).

### HUD Tweaks

Changes the HUD in levels. Where the HUD does not cover the picture, more of the level is visible. The HUD keeps its place
and size in the pause menu. The pause menu shows the HUD even with Show HUD off.

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| Crystal Tracker | On, Off | On | Shows the three crystal shards of the level under the lives. |
| HUD Position | Bottom Left, Bottom Middle, Bottom Right, Top Left, Top Middle, Top Right | Bottom Middle | Sets where the HUD is. |
| HUD Size | 25% to 100%, in steps of 5 | 100% | Sets the size of the HUD. At 100% it is as wide as the picture. |
| HUD Style | 1 to 5 | The setting in the save file | Changes the Display setting of the game, which is part of the save file. Not available while the game is shared online. |
| Show HUD | On, Off | On | Shows or hides the HUD. |
| Span Width | On, Off | Off | Fills the width of the picture with the edges of the HUD. The HUD keeps its original shape in widescreen. |

### Kirby Colors

Changes Kirby's color in levels, cutscenes and minigames.

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| P1 Kirby Color to P4 Kirby Color | Default, Pink, Yellow, Green, Blue, and the names in `colors.txt` | Default | Sets the color of each player's Kirby. |

To add a color:

1. Open **Add-Ons** > **Mods** and select **Mods Folder**.
2. Open `kirby-colors/colors.txt` in a text editor.
3. Add a line in this format: `Name = body, cheeks, eyes, feet`.
4. Save the file and restart HALBERD.

```text
Sky = 88C8F8, F88080, game, 4060C0
```

| Part | Values |
| --- | --- |
| Body, feet | A color as `RRGGBB` |
| Cheeks | A color, or `none` |
| Eyes | `game` keeps the game's eyes. One color replaces the blue in them. `whole` and a color fills them. A second color after `whole` is their shine. |

### Kirby Tweaks

| Option | Values | Default | Effect |
| --- | --- | --- | --- |
| Speed | 1.00x to 3.00x, in steps of 0.25 | 1.50x | Multiplies Kirby's speed. |
| Always Run | On, Off | Off | Kirby runs without a double tap. |
| Run Button | On, Off | Off | Kirby runs while the player holds Z. With Always Run on, Kirby walks while the player holds Z. |
| Max Health | 1 to 6 | 6 | Sets the most health Kirby can have. |
