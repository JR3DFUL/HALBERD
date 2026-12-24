# Packaging

This page covers how to pack a mod, choose its version, and share it.

## Do not distribute original game files

Do not distribute any of these:

- ROMs, complete or in part
- Files from **Dump Assets** that you did not replace with your own work
- Machine code, text, music, sounds, models or pictures of the original game
- ROM hacks as a patched ROM. Share the `.bps` patch.

Users supply their own ROM.

## File to share

| Type | File | Where users put it |
| --- | --- | --- |
| Asset pack | `.zip` with the files of the pack | `asset_packs` |
| Cheat | `.toml` | `cheats` |
| Mod with code | `.nrm` from `RecompModTool` | `mods` |
| ROM hack | `.bps` | `romhacks` |
| Filter | `.zip` with the preset and all its shaders. Users extract it. | `filters/screen` or `filters/texture` |

A `.zip` of an asset pack has the same folders inside as the pack's folder.

To add files such as `lighting.toml` to an `.nrm`, list them in `additional_files` in [`mod.toml`](mod-format.md#input-fields).

## Version

The version has three numbers: major, minor and patch.

| Change | Example |
| --- | --- |
| A mod that depends on yours no longer works | `1.4.2` to `2.0.0` |
| New functions or options | `1.4.2` to `1.5.0` |
| Fixes | `1.4.2` to `1.4.3` |

HALBERD checks only that a dependency is not older than the version the other mod names.

Set `minimum_recomp_version` to the oldest version of HALBERD you tested.

Do not change `id` between versions. HALBERD saves the user's options under it.

## Before you share it

1. Test the packed file in an empty data folder. Set the folder with `--data-dir`:

   ```sh
   halberd-recomp --data-dir test-data kirby64.z64
   ```

2. Check `halberd.log` for errors.
3. Name the version of HALBERD you tested.
4. Name the license of your code and files.

## Add a mod to HALBERD

1. Put the folder of the mod in `recomp/mods`, with its code in `src`.
2. Run `recomp/mod-api/build.sh <folder>`.
3. Open a pull request with the folder and the files the script made.
