# Lighting files

Path tracing works out shapes, colors, shadows, the sun and the sky from what the game draws. A
`lighting.toml` file tells it the rest: which textures give off light, which are water, ice or crystal,
which models glow, and how a level should look. HALBERD's own is
[`recomp/lighting.toml`](../recomp/lighting.toml).

## Where it goes

| What you are making | Where |
| --- | --- |
| Lighting only, or lighting and textures | An asset pack: `asset_packs/<your pack>/lighting.toml` |
| A mod with new levels, enemies or textures | In the mod: `mods/<your mod>/lighting.toml`, next to its `mod.json` |
| A ROM hack (`.bps`) | In its folder in `mods`, next to `patch.bps` |

The file is the same in all of them. An asset pack or mod can also be a `.zip` or `.nrm` with the file in it.
HALBERD reads a file in a folder again when you save it, so you can see changes while you play.

## What wins

Files are laid over each other in this order:

1. HALBERD's own
2. The ROM hack that is on
3. The other mods that are on, from the bottom of the list to the top
4. The asset packs that are on, from the bottom of the list to the top

**Only what a file gives is changed.** A file with `light = 5` for the lava changes the lava's brightness, and
all the other values stay. To switch something off, set it to `0` or `false`.

With a ROM hack on, HALBERD's own `[level]` entries for numbered levels are left out, since the levels are not
the same ones. Its textures and models still count.

## The file

```toml
version = 1

[look]                       # the whole game
bounce_color = 1.5

[texture.fe38d47ec0e9aaad]   # one texture
name = "Lava"
light = 5.0
color = "#ff6020"

[model.10032]                # one model
light = 2.0

[level.1-2]                  # one level
sky_color = "#ff9040"
sun = 0.7

[level.1-2-3]                # only its third room
sun = 0.4
```

`name` is for you, and can be in any `[texture]`, `[model]` or `[level]`. A mistake is shown under the pack in
Esc > Assets (for a mod, in the log) with its line, and the rest of the file is still used.

### `[look]` and `[level]`

1 is HALBERD's look, 0 is none, 2 is twice as much, up to 4. A level's value replaces the one from `[look]`, and a
room's replaces the level's.

| Key | |
| --- | --- |
| `sun` | Strength of the sun |
| `sky` | Strength of the light from the sky and all around |
| `bounce` | Strength of the light that comes off surfaces |
| `bounce_color` | How much of a surface's color that light has |
| `highlights` | How bright and pale the brightest parts get |
| `shade_color` | How deep colors get in the shade |

Only in a `[level]`:

| Key | |
| --- | --- |
| `sky_color`, `sun_color` | `"#rrggbb"`; without it, taken from the game |
| `clouds` | `true`: the ground is cloud, and light goes through it |
| `gems` | `true`: bright rocks without a texture are gems |
| `sea` | `true`: flat blue surfaces without a texture are water |
| `snow` | `true`: white ground is snow, with bluish light |

Levels are `world-level` or `world-level-room`, all counted from 1. The screens are `title`, `planets` (the
planet select) and `map` (the level select).

### `[texture.ID]`

| Key | |
| --- | --- |
| `light` | Light it gives off to what is around it, 0 to 20 (lava: 3) |
| `lamp` | Light it gives off as one small lamp, 0 to 20 (the star lamps in 1-3: 0.9) |
| `color` | `"#rrggbb"`, the color of that light; without it, the texture's own |
| `shine` | How much it mirrors, 0 to 1 (water: 0.9) |
| `bend` | How much is seen through it, out of place, 0 to 1 (ice: 0.3) |
| `waves` | How much its surface moves, 0 to 4 (water: 1) |
| `crystal` | `true`: each face bends what is behind it its own way |

### `[model.ID]`

| Key | |
| --- | --- |
| `light` | Light its solid parts give off, 0 to 20 (a star: 0.35, the flame enemy: 4.5) |
| `effect_light` | Light its see-through parts give off (flames, sparks), 0 to 20 |
| `color` | `"#rrggbb"`, the color of that light; without it, its own |

## Finding the IDs

Press **Dump Textures** in Esc > Assets with path tracing on, and play the part you want to change. In
`asset_dump` you get:

- a picture of each texture. Its ID is the first 16 characters of its name: `fe38d47ec0e9aaad.v5.png` is
  `[texture.fe38d47ec0e9aaad]`. The same names work for texture packs, and a replaced texture keeps its ID.
- `models.txt`: the ID of each model and where it was first seen. To find out which is which, give one a
  `light` of 10 and look.
- `lighting.toml`: HALBERD's own file, to copy entries from.
