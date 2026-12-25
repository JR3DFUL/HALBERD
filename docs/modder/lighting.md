# Lighting

This page covers the format of `lighting.toml`, which sets how path tracing lights textures, models and levels.

The file has an effect only while [path tracing](../player/enhancements.md#path-tracing) is on. HALBERD's own file is
[`recomp/lighting.toml`](../../recomp/lighting.toml).

## Location

| Mod type | Location |
| --- | --- |
| Asset pack | `asset_packs/<pack>/lighting.toml` |
| Mod with code | `mods/<mod>/lighting.toml` |
| ROM hack | `romhacks/<hack>/lighting.toml` |

The file can also be at the top of a `.zip` or `.nrm`. If it is in a folder, HALBERD reads it again each time you save it.

## Order

HALBERD applies the files in this order. A later file replaces the values of an earlier one.

1. HALBERD's own file
2. The ROM hack that is on
3. The mods that are on, from the last to the first in the load order
4. The asset packs that are on, from the bottom to the top of the list

A file changes only the values it contains. To turn a value off, set it to `0` or `false`.

With a ROM hack on, HALBERD does not use its own `[level]` sections for numbered levels.

## File

```toml
version = 1

[look]
bounce_color = 1.5

[texture.fe38d47ec0e9aaad]
name = "Lava"
light = 5.0
color = "#ff6020"

[model.10032]
light = 2.0

[level.1-2]
sky_color = "#ff9040"
sun = 0.7

[level.1-2-3]
sun = 0.4
```

| Section | Applies to |
| --- | --- |
| `[look]` | The whole game |
| `[texture.ID]` | One texture |
| `[model.ID]` | One model |
| `[level.W-S]` | Stage S of world W, both from 1 |
| `[level.W-S-R]` | Room R of the stage, from 1 |
| `[level.title]`, `[level.planets]`, `[level.map]` | The title screen, planet select and level select |

`name` is a note for you. `[texture]`, `[model]` and `[level]` sections can have one.

A room replaces the values of its level, and a level replaces the values of `[look]`.

## Keys of look and level

The values are from 0 to 4. 1 is the default of HALBERD.

| Key | Effect |
| --- | --- |
| `sun` | Strength of the sun |
| `sky` | Strength of the light from the sky |
| `bounce` | Strength of the light that surfaces reflect |
| `bounce_color` | How much color that light takes from the surface |
| `highlights` | Brightness of the brightest areas |
| `shade_color` | Strength of colors in the shade |

These keys work only in a `[level]` section:

| Key | Value | Effect |
| --- | --- | --- |
| `sky_color` | `"#rrggbb"` | Color of the light from the sky. Without it, HALBERD uses the color of the game's sky. |
| `sun_color` | `"#rrggbb"` | Color of the sun |
| `clouds` | `true`, `false` | The ground is cloud, and light passes through it. |
| `gems` | `true`, `false` | Bright rocks without a texture are gems. |
| `sea` | `true`, `false` | Flat blue surfaces without a texture are water. |
| `snow` | `true`, `false` | White ground is snow. |
| `one_color` | 0 to 1 | How much of the light has only the color of the sky. Without it, HALBERD finds dark places of one color, such as Dark Star. |
| `color_light` | 0 to 20 | Light that the strong colors in the textures of the level give off. Gray parts of a texture do not. |
| `walls` | `true`, `false` | The background is the walls of the room, and lights shine on it. |

## Keys of texture

| Key | Value | Effect |
| --- | --- | --- |
| `light` | 0 to 20 | Light the texture gives off. HALBERD's lava has 3. |
| `lamp` | 0 to 20 | Light the texture gives off as one small lamp. HALBERD's star lamps have 0.9. |
| `color` | `"#rrggbb"` | Color of that light. Without it, HALBERD uses the texture's color. |
| `shine` | 0 to 1 | Strength of the reflection. HALBERD's water has 0.8 to 0.9. |
| `bend` | 0 to 1 | How much is visible through the surface, moved out of place |
| `waves` | 0 to 4 | Movement of the surface. HALBERD's water has 1. |
| `crystal` | `true`, `false` | Each face moves what is behind it in a different direction. |
| `halo` | 0 to 20 | Bloom around the parts of an object with this texture, in `color`. Works only together with `light` or `lamp`. |

## Keys of model

| Key | Value | Effect |
| --- | --- | --- |
| `light` | 0 to 20 | Light the solid parts give off |
| `effect_light` | 0 to 20 | Light the transparent parts give off, such as flames |
| `color` | `"#rrggbb"` | Color of that light. Without it, HALBERD uses the model's color. |
| `tint` | `"#rrggbb"` | Color laid over the solid parts. Works only together with `light`. |
| `halo` | 0 to 20 | Bloom around the solid parts, in their own color. The model keeps its own shading. With `light`, that shading is the one of the game. |
| `clear` | `true`, `false` | The halo is also around transparent parts, as on a crystal. |

## Find an ID

1. Select **Dump Assets** in **Add-Ons** > **Asset Packs**.
2. Open the `textures` folder in `asset_dump`.
3. Find the texture.

| ID | Where it is |
| --- | --- |
| Texture | The file name without `.png`: `7003E_32x32.png` is `[texture.7003E_32x32]`. The hash in `rt64.json` also works. |
| Model | The name of the folder: files in `Characters/100CB` belong to `[model.100CB]`. |

To check which model an ID belongs to, set its `light` to 10 and look at the game.

A texture that an asset pack replaces keeps its ID.

## Errors

If a value is wrong, HALBERD ignores it and uses the rest of the file. For an asset pack, the menu shows the line under
the pack in **Add-Ons** > **Asset Packs**. For mods and ROM hacks, the line is in `halberd.log`.
