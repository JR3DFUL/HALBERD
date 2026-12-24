# Asset packs

This page covers the files of an asset pack and how to make one.

An asset pack replaces textures, pictures, models, music and sounds. It can also have a [lighting file](lighting.md).

## Get the original files

1. Open **Add-Ons** > **Asset Packs** in the menu.
2. Select **Dump Assets**.
3. Select **Dump Folder**.

HALBERD reads the files from your ROM and saves them in `asset_dump` in the data folder:

| In `asset_dump` | Contents | Format |
| --- | --- | --- |
| `textures/` | Textures of models and particles, in folders by use | `.png` |
| `pictures/` | Whole pictures: skies, menus, HUD, text, cutscenes | `.png` |
| `models/` | Models and rooms | `.bin` |
| `music/` | Songs | `.mid` |
| `sounds/Effects/` | Sound effects | `.wav` |
| `sounds/Instruments/` | Instruments of the songs | `.wav` |
| `lighting.toml` | HALBERD's own lighting | |
| `rt64.json` | List of the textures with the hashes of RT64, the renderer of HALBERD | |

Do not distribute these files. See [Packaging](packaging.md#do-not-distribute-original-game-files).

## Make a pack

1. Create a folder in `asset_packs` in the data folder. Its name is the name of the pack in the menu.
2. Copy the files you want to change from `asset_dump` into it. Keep the file names.
3. Edit the files.
4. Turn on the pack in **Add-Ons** > **Asset Packs**.

```text
asset_packs/
  My Pack/
    textures/
    pictures/
    models/
    music/
    sounds/
    lighting.toml
```

| Files | Folder in the pack |
| --- | --- |
| Textures | Any folder |
| Pictures, models, music, sounds | A folder with the same name as in `asset_dump` |
| `lighting.toml` | The top folder of the pack |

A pack can also be a `.zip` or `.rtz` file with the same contents.

## Test a pack

| Change | When it applies |
| --- | --- |
| Textures, pictures, music, sounds | When you turn the pack off and on |
| Models | When the game loads the model again, at the latest in the next level |
| `lighting.toml` | When you save it, if the pack is a folder |

The menu shows `Nothing for the game found in it.` if no file has a name HALBERD knows.

## File names

The names are the numbers of the files in the game.

| Name | Meaning |
| --- | --- |
| `7003E_32x32.png` | File `003E` of bank 7, 32 x 32 pixels. A bank is a group of files in the ROM. |
| `100DA_100DB_32x32.png` | File `100DA` with the palette `100DB` |
| `10067-A10_16x16.png` | A texture inside the model `10067` |
| `P10002-D20_32x32.png` | A texture of a particle |
| `013 Pop Star.mid` | Song 13. HALBERD uses only the number. |

## Textures and pictures

- The format is `.png`. Textures can also be `.dds`.
- The size can differ from the original.
- The digits, health, stars and ability names of the HUD are pictures of their own.
- Packs made with the tools of RT64 also work. They have an `rt64.json`, or files named by RT64's hash.

## Models

A model file has the format of the game: vertices, drawing commands and moving textures. HALBERD does not convert other 3D
formats. A model uses the textures that the game already has.

The shape that Kirby walks on is not part of the model of a room.

## Music

| Format | Played with |
| --- | --- |
| `.ogg` (Vorbis), `.wav` | The recording itself |
| `.mid` | The instruments of the game |

| Format | Start of the repeat | End of the repeat |
| --- | --- | --- |
| Recording | Tag `LOOPSTART`, in samples | Tag `LOOPLENGTH`, in samples |
| `.mid` | Controller 102 | Controller 103 |

A recording without tags repeats as a whole, if the game repeats the song.

## Sounds

The game plays sounds at 32,000 Hz with one channel. HALBERD converts other `.wav` files. It uses the loop points in the
file.
