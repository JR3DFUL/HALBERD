HALBERD's filters
=================

RetroArch "slang" shader presets (.slangp) for the menu's Graphics >
Textures settings. Each list has its own folder:

texture/ - 2D Texture Filter: enlarges each texture once, the first time it
           is drawn, and keeps the result in cache/textures in the data
           folder (Graphics > Clear Filter Cache deletes it). Built in
           (no preset needed): xBRZ (CPU) and Pixelated 1:1, 1/2 and 1/4.
  ScaleFX         scalefx.slangp          3x
  xBRZ 4x         xbrz-4x.slangp          4x
  xBRZ Freescale  xbrz-freescale.slangp   4x

screen/ - Screen Filter: runs on the whole picture every frame, at the
          game's own resolution. The CRT and LCD filters look best with
          Resolution set to 240p (Original).
  CRT Geom        crt-geom.slangp         a curved CRT
  CRT Lottes      crt-lottes.slangp       scanlines and a shadow mask
  LCD Grid        lcd-grid.slangp         a handheld LCD's pixel grid
  ScaleFX         scalefx.slangp          pixel-art edge smoothing
  xBRZ Freescale  xbrz-freescale.slangp   xBRZ at the window's size

shaders/ - the shader files the presets use.

More filters
------------
HALBERD puts these filters into the "filters" folder of its data folder too
(Graphics > Filters Folder opens it), each time it starts: a file that is
missing comes back, one you changed stays as it is. The folder next to the
program is replaced when HALBERD is updated, so put your own presets into the
data folder's: in its "texture" folder for the 2D Texture Filter list,
in its "screen" folder for the Screen Filter list. Any preset from libretro's
collection works, e.g. copy folders of
https://github.com/libretro/slang-shaders (with the "include" folder some
of them use) into "screen". The lists show every .slangp they find there,
by name (a * marks your own), the next time a list is opened.

Licences
--------
See LICENSES.txt. Each shader keeps its own licence notice at its top.
