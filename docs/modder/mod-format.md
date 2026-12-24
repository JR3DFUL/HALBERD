# Mod format

This page covers the files of a mod with code, the fields of its manifest, load order, conflicts and error messages.

## Folder layout

A mod is a folder in `mods`, or a `.nrm` file. An `.nrm` file is a ZIP archive with the same files.

```text
mods/
  more_lives.nrm
  another_mod/
    mod.json
    mod_syms.bin
    mod_binary.bin
    lighting.toml
```

| File | Contents |
| --- | --- |
| `mod.json` | Manifest. `RecompModTool` makes it from `mod.toml`. |
| `mod_syms.bin` | Names and addresses of the mod's functions, hooks and imports |
| `mod_binary.bin` | Machine code and data of the mod |
| `lighting.toml` | Optional. See [Lighting](lighting.md). |

## mod.toml

You write `mod.toml`. It has the sections `[manifest]` and `[inputs]`. Paths are relative to the file.

### Manifest fields

| Field | Required | Value |
| --- | --- | --- |
| `id` | Yes | Letters, digits and `_`. The first character is not a digit. If you change it, users lose their settings for the mod. |
| `version` | Yes | Three numbers: `"1.0.0"`. A label can follow: `"1.0.0-beta"`. |
| `display_name` | Yes | Name in the menu |
| `authors` | Yes | List of names |
| `game_id` | Yes | `"kirby64"` |
| `minimum_recomp_version` | Yes | Oldest version of HALBERD the mod works with, without a label |
| `description` | No | Text about the mod |
| `short_description` | No | One sentence about the mod |
| `dependencies` | No | Mods it needs: `["their_id:1.0.0"]`. The version is the oldest that works. |
| `optional_dependencies` | No | Mods it uses if they are present, in the same format |
| `native_libraries` | No | Libraries for the computer's own processor. Not tested with HALBERD. |

### Input fields

| Field | Required | Value |
| --- | --- | --- |
| `elf_path` | Yes | The linked file from the compiler |
| `mod_filename` | Yes | Name of the `.nrm`, without the ending |
| `func_reference_syms_file` | Yes | Path to `recomp/symbols/kirby.us.syms.toml` |
| `data_reference_syms_files` | Yes | List with the path to `recomp/symbols/kirby.us.data.syms.toml` |
| `additional_files` | No | List of more files for the `.nrm`, such as `lighting.toml` |

### Options

Each `[[manifest.config_options]]` adds an option under the mod in the menu.

| Field | Types | Value |
| --- | --- | --- |
| `id` | All | Name for your code |
| `name` | All | Name in the menu |
| `description` | All | Text about the option |
| `type` | All | `"Number"`, `"Bool"`, `"Enum"` or `"String"` |
| `default` | All | Value until the user changes it. For an Enum, one of its options. |
| `min`, `max`, `step` | Number | Range and step of the slider |
| `precision` | Number | Decimal places in the menu |
| `percent` | Number | `true` adds `%` in the menu |
| `options` | Enum | List of names |

```toml
[[manifest.config_options]]
id = "difficulty"
name = "Difficulty"
description = "How hard enemies hit."
type = "Enum"
options = ["Easy", "Normal", "Hard"]
default = "Normal"
```

[API](api.md#options) lists the functions that read options. Options change while the game runs, so read them each time
you use them.

## Load order

The user sets the order with the arrows under **Load Order** in the menu. It decides the order in which hooks on the same
function run, and which `lighting.toml` applies last.

## Conflicts

| Case | Result |
| --- | --- |
| Two mods hook the same function. | Both hooks run. |
| Two mods replace the same function. | HALBERD loads one. The other is turned off with the message `Conflicts with other mod`. |
| A dependency is missing or too old. | The mod is turned off. |
| A dependency is turned off. | HALBERD turns it on with the mod. |

## Error messages

HALBERD shows the message under the mod in the menu and writes it to `halberd.log`.

| Message | Cause |
| --- | --- |
| `Mod is missing a mod.json` | The files are in a folder inside the folder or archive. |
| `Missing required field in mod.json` | The manifest is not complete. |
| `Mod is for a different game` | `game_id` is not `kirby64`. |
| `Duplicate mod found` | Two mods have the same `id`. |
| `Mod requires a newer version of this project` | `minimum_recomp_version` is newer than HALBERD. |
| `Missing dependency`, `Wrong dependency version` | A mod in `dependencies` is missing or too old. |
| `Reference symbol does not exist` | The mod uses a name that is not in `recomp/symbols`. |
| `Function to be hooked does not exist` | A hook names a function that is not in `recomp/symbols`. |
| `Function to be replaced does not exist` | The same, for a replacement. |
| `Imported function not found` | The mod it imports from does not export the function. |
| `Event for callback not found` | The mod it names does not have the event. |
| `Conflicts with other mod` | Another mod replaces the same function. |
