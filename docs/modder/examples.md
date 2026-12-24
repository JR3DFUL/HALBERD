# Examples

This page has a minimal working example of each mod type.

The paths are relative to the [data folder](../player/saves.md#data-folder).

## Asset pack

This pack replaces the pattern of the grass in stage 1-1.

1. Create the folder `asset_packs/Plain Grass`.
2. Save any `.png` picture in it as `70029_32x32.png`.
3. Turn on **Plain Grass** in **Add-Ons** > **Asset Packs**.

## Lighting file

Save this as `asset_packs/Plain Grass/lighting.toml`. With path tracing on, the sun is weaker and the grass gives off
light.

```toml
version = 1

[look]
sun = 0.7

[texture.70029_32x32]
light = 2.0
```

## Kirby color

Add this line to `mods/kirby-colors/colors.txt`, then restart HALBERD:

```text
Sky = 88C8F8, F88080, game, 4060C0
```

## Code

Save this as `cheats/three-health.toml`, then restart HALBERD. Kirby's health stays at 3.

```toml
name = "Three Health"
codes = """
810D6E50 4040
810D6E52 0000
"""
```

## Code with a value to pick

Save this as `cheats/lives.toml`, then restart HALBERD. The menu shows a slider under the cheat. The HUD shows one life less
than the value.

```toml
name = "Pick Lives"
codes = "800D6E4F 00??"
```

## Mod with code

[`docs/mod-template`](../mod-template) is a complete mod. [Setup](setup.md#build-the-mod-template) has the steps to build
it. This is its code:

```c
#include "halberd_mod.h"

extern s32 gKirbyLives;  // one more than the HUD shows

// func_800A9AA8 loads a level's setup block (collision, paths, enemies).
HOOK("func_800A9AA8") void on_level_setup(u32 block, s32 kind) {
    const s32 lives = (s32)recomp_get_config_u32("lives") + 1;
    if (gKirbyLives < lives) gKirbyLives = lives;
}
```

[Work with another mod](patches.md#work-with-another-mod) has an example with two mods.

## ROM hack

Copy a `.bps` patch for the USA ROM to `romhacks/my-hack.bps`, then restart HALBERD. The menu shows it as "My Hack".

## Filter

This screen filter removes the color from the picture.

1. Save this as `filters/screen/gray/gray.slangp`:

   ```text
   shaders = 1

   shader0 = gray.slang
   scale_type0 = viewport

   parameters = "GRAY_AMOUNT"
   GRAY_AMOUNT = 1.0
   ```

2. Save this as `filters/screen/gray/gray.slang`:

   ```glsl
   #version 450

   layout(push_constant) uniform Push {
       vec4 SourceSize;
       vec4 OutputSize;
       float GRAY_AMOUNT;
   } params;

   #pragma parameter GRAY_AMOUNT "Amount" 0.0 0.0 1.0 0.05

   layout(std140, set = 0, binding = 0) uniform UBO {
       mat4 MVP;
   } global;

   #pragma stage vertex
   layout(location = 0) in vec4 Position;
   layout(location = 1) in vec2 TexCoord;
   layout(location = 0) out vec2 vTexCoord;

   void main() {
       gl_Position = global.MVP * Position;
       vTexCoord = TexCoord;
   }

   #pragma stage fragment
   layout(location = 0) in vec2 vTexCoord;
   layout(location = 0) out vec4 FragColor;
   layout(set = 0, binding = 2) uniform sampler2D Source;

   void main() {
       vec3 color = texture(Source, vTexCoord).rgb;
       float gray = dot(color, vec3(0.299, 0.587, 0.114));
       FragColor = vec4(mix(color, vec3(gray), params.GRAY_AMOUNT), 1.0);
   }
   ```

3. Select **Gray** in **Display** > **Screen Filter**.
