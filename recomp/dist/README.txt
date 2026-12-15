HALBERD -- Kirby 64: The Crystal Shards, recompiled for PC
==========================================================

HALBERD runs Kirby 64: The Crystal Shards (N64, USA) natively on your
computer. It does not include the ROM or any of the game's graphics, sound
or text: you need your own ROM of the USA release (a .z64, .v64 or .n64
file, or a .zip holding one).

How to play
-----------
1. Start halberd-recomp (halberd-recomp.exe on Windows, HALBERD.app on a
   Mac). In RecompLauncher, pick your ROM on the setup screen instead.
2. The first time, HALBERD asks for your ROM and checks it. It keeps a copy
   in its data folder, so it only asks once.
3. Keyboard: arrow keys = D-pad (this moves Kirby), X / C / Z = A / B / Z,
   Return = START, W A S D = stick, I J K L = C buttons, A / S = L / R.
   F11 or Alt+Enter = fullscreen, Ctrl+Q = quit. Controllers (Xbox,
   PlayStation, Switch Pro, ...) work too, up to four players.
4. Escape (or a controller's Back button) opens the settings menu:
   graphics, widescreen, higher frame rates, audio and controls, changed
   while you play and saved for next time.

Your files
----------
Saves, settings.toml (every option, with comments) and halberd.log are in
the data folder:
  Windows  %APPDATA%\halberd-recomp
  Linux    ~/.local/share/halberd-recomp
  macOS    ~/Library/Application Support/halberd-recomp
  RecompLauncher: recompdata in the game's folder.
To keep everything next to the program instead, create an empty file named
portable.txt here; the data then goes to halberd-data/.

Needs a graphics card with Vulkan (Windows: Direct3D 12 or Vulkan; macOS:
Metal).

More: https://github.com/JR3DFUL/HALBERD -- report problems there, not to
the projects HALBERD is built on (N64Recomp, N64ModernRuntime, RT64).
HALBERD is free software under the GPL-3.0 (COPYING); the licences of the
libraries it includes are in licenses/.
