HALBERD's filters
=================

RetroArch "slang" shader presets (.slangp) for the menu's Graphics >
Textures > 2D Texture Filter and Screen Filter:

  ScaleFX           scalefx.slangp        pixel-art edge smoothing, 3x
  xBRZ 4x           xbrz-4x.slangp        xBRZ, 4x
  xBRZ Freescale    xbrz-freescale.slangp xBRZ at any size (textures: 4x)
  CRT Geom          crt-geom.slangp       a curved CRT
  CRT Lottes        crt-lottes.slangp     scanlines and a shadow mask
  LCD Grid          lcd-grid.slangp       a handheld LCD's pixel grid

A screen filter runs on the whole picture every frame, at the game's own
resolution (Graphics > Display > Resolution; the CRT and LCD filters look
best at 240p (Original)). A 2D texture filter enlarges every texture once,
the first time it is drawn, and keeps the result in cache/textures in the
data folder.

More filters
------------
This folder is replaced when HALBERD is updated. Put your own presets in
the "filters" folder of HALBERD's data folder instead (Graphics > Filters
Folder opens it): any preset from libretro's collection works, e.g. copy
the "crt", "edge-smoothing" or "handheld" folders of
https://github.com/libretro/slang-shaders there (with the "include" folder
some of them use). The menu lists every .slangp it finds there, by name
(a * marks your own), the next time a list is opened.

Licences
--------
See LICENSES.txt. Each shader keeps its own licence notice at its top.
