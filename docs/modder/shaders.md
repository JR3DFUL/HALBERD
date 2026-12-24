# Shaders

This page covers the format of filters, their parameters, and how HALBERD loads them.

## Format

Filters are RetroArch `slang` presets. A preset is a `.slangp` text file that lists one or more `.slang` shaders, which
are written in GLSL. HALBERD runs them with [librashader](https://github.com/SnowflakePowered/librashader). Presets in
`.glslp` or `.cgp` format do not work.

Presets do not work on macOS.

## Location

| Kind | Folder in the data folder | Runs on |
| --- | --- | --- |
| Screen filter | `filters/screen` | The whole picture, every frame |
| Texture filter | `filters/texture` | Each texture once, when it first appears. HALBERD saves the result in `cache/textures`. |

| Rule | Details |
| --- | --- |
| Subfolders | HALBERD searches up to 8 levels deep. |
| Name | The menu shows the file name with spaces and capitals: `crt-geom.slangp` is "CRT Geom". |
| Mark | Presets from the data folder have a `*`. |
| Same path | A preset with the same path as an included one replaces it. |
| Update | HALBERD searches the folders each time you open the list in the menu. |

The included presets are in [`recomp/filters`](../../recomp/filters).

## Scale of texture filters

HALBERD multiplies the `source` scales of all passes in the preset. The result is the size of the new texture, 1 to 8 times
the original. A preset whose last pass has the scale type `viewport` runs at 4 times.

## Parameters

The menu has no settings for the parameters of a shader. Set them in the preset:

```text
parameters = "GRAY_AMOUNT"
GRAY_AMOUNT = 1.0
```

[Examples](examples.md#filter) has a preset with a parameter.

## Errors

If a preset cannot be loaded, the menu shows the reason under the setting. `halberd.log` has the details.

If HALBERD closes while it starts a preset, it turns the preset off at the next start.
