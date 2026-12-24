# ROM hacks

This page covers which ROM hacks HALBERD runs and how to prepare one.

ROM hack support is **Partial**.

| Change in the ROM | Works |
| --- | --- |
| Levels, graphics, text and other data | Yes |
| Machine code within the game's own functions | Yes |
| Machine code in places where the game has no function | Not reliably. HALBERD recompiles only the functions in `recomp/symbols`. |

Use a [mod with code](patches.md) to add code.

## Requirements

- The ROM hack is for the USA version.
- The patch is in the BPS format, a file format for the differences between two files.
- The patch is made from the unchanged `.z64` ROM. [Supported ROM](../player/install.md#supported-rom) has its checksum.

## Make a patch

1. Make the ROM hack from the unchanged USA `.z64` ROM.
2. Create a BPS patch from the unchanged ROM to yours, for example with [Floating IPS](https://github.com/Alcaro/Flips).
3. Copy the `.bps` file into the `romhacks` folder of the data folder.
4. Start HALBERD.
5. Turn the ROM hack on in **Add-Ons** > **ROM Hacks**.
6. Select **Restart**.

HALBERD applies the patch in memory. The ROM file does not change.

## Folder

HALBERD makes a folder for each `.bps` file in `romhacks`:

```text
romhacks/
  my-hack/
    patch.bps
    mod.json
    lighting.toml
```

| File | Contents |
| --- | --- |
| `patch.bps` | Your patch |
| `mod.json` | Manifest. HALBERD makes it from the file name. |
| `lighting.toml` | Optional. See [Lighting](lighting.md). |

You can change these fields in `mod.json`:

| Field | Value |
| --- | --- |
| `display_name` | Name in the menu |
| `authors` | List of names |
| `version` | Three numbers: `"1.0.0"` |

Do not change `id`. The save of the ROM hack is in `saves/<id>/`.

## Limits

- Only one ROM hack can be on.
- ROM hacks are off during online play.

## Error messages

| Message | Cause |
| --- | --- |
| `This is not a BPS patch.` | The file has another format. |
| `The patch file is damaged.` | The checksum of the patch is wrong. |
| `This patch is for a different ROM.` | The patch is not made from the unchanged USA `.z64` ROM. |
| `The patch could not be applied.` | The result is not what the patch describes. |
| `Only one ROM hack can be on.` | Another ROM hack is on. |
| `Its folder needs one .bps file.` | The folder has no `.bps` file, or more than one. |
