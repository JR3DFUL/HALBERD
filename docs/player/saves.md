# Saves

This page covers where HALBERD keeps your files, how to back up a save, and which saves work together.

## Data folder

HALBERD keeps its files in the data folder. To open it, select **General** > **Open the Data Folder** in the menu.

| System | Data folder |
| --- | --- |
| Windows | `%APPDATA%\halberd-recomp\` |
| Linux | `~/.local/share/halberd-recomp/` |
| macOS | `~/Library/Application Support/halberd-recomp/` |
| RecompLauncher | `recompdata` in the game's folder |
| Portable Mode | `halberd-data` next to the program |

On Linux, HALBERD uses `$XDG_DATA_HOME/halberd-recomp/` if `XDG_DATA_HOME` is set.

| File or folder | Contents |
| --- | --- |
| `saves` | Saves |
| `settings.toml` | [Settings](settings.md#settings-file) |
| `mod_config` | Options of the mods |
| `asset_packs`, `cheats`, `mods`, `romhacks` | [Add-ons](mods.md) |
| `filters` | [Filters you add](enhancements.md#add-filters) |
| `asset_dump` | Files that **Dump Assets** saves |
| `cache` | Files HALBERD makes again if they are missing |
| `halberd.log` | Log of the last run |
| `crash-report.txt` | Report of the last crash |
| `kirby64.n64.us.1.0.z64` | Copy of your ROM |

## Save location

| Save | File |
| --- | --- |
| The game | `saves/kirby64.n64.us.1.0.bin` |
| A ROM hack | A file in its own folder in `saves` |
| Online | The host's save, on the host's computer |

## Back up a save

1. Close HALBERD.
2. Copy the `saves` folder from the data folder to another place.

## Restore a save

1. Close HALBERD.
2. Copy the `saves` folder back into the data folder.
3. Replace the existing files.

## Copy before cheats

Before the first cheat that changes your save, HALBERD copies the save to `saves/kirby64.n64.us.1.0.bin.before-cheats`.
It makes this copy once. To restore it:

1. Turn off the cheats in the menu.
2. Close HALBERD.
3. Delete `kirby64.n64.us.1.0.bin`.
4. Rename `kirby64.n64.us.1.0.bin.before-cheats` to `kirby64.n64.us.1.0.bin`.

## Compatibility

- Saves work on Windows, Linux and macOS.
- Saves from older versions of HALBERD work in newer versions.
- A ROM hack does not use the save of the game or of another ROM hack.

## Portable Mode

Portable Mode keeps your files in a `halberd-data` folder next to the program.

1. Open **General** in the menu.
2. Turn on **Portable Mode**.
3. Restart HALBERD.

HALBERD copies your files to the new folder when it closes. The files in the old folder stay. You can also create an
empty file named `portable.txt` next to `halberd-recomp.exe`, the AppImage or `HALBERD.app`. HALBERD then starts without
your existing files.

Portable Mode is not available with RecompLauncher, or if the data folder is set on the command line.
