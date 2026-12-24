# Install

This page covers the requirements, the supported ROM, and how to install, start, update and remove HALBERD.

## Requirements

| System | Version | Graphics card |
| --- | --- | --- |
| Windows (64-bit) | | Direct3D 12 or Vulkan |
| Linux (64-bit x86) | glibc 2.35 or newer, for example Ubuntu 22.04 | Vulkan |
| macOS (Apple silicon) | 13 or newer | Metal |

macOS is **Partial**: not every release has a macOS download, and shader filters do not work on it.

## Supported ROM

HALBERD does not include the game. You must supply your own ROM of Kirby 64: The Crystal Shards (USA). Other versions
and changed ROMs are rejected.

| Field | Value |
| --- | --- |
| Version | USA |
| Game code | `NK4E` |
| File types | `.z64`, `.v64`, `.n64`, or a `.zip` that contains one of them |
| Size (`.z64`) | 33,554,432 bytes |
| CRC32 (`.z64`) | `20a1c120` |
| SHA-1 (`.z64`) | `6cea2d46b929a3bb347b060a77fccc83526fb855` |

## Install with RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs and updates HALBERD. It asks for your ROM during setup.

## Install by hand

1. Open the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest).
2. Download the file for your system.
3. Follow the row for your file in the table.

| System | File name ends in | Setup |
| --- | --- | --- |
| Windows | `Windows-x64.zip` | Extract all files, then open `halberd-recomp.exe`. |
| Linux | `Linux-x64.AppImage` | Make the file executable, then open it. |
| Linux | `Linux-x64.tar.xz` | Extract all files, then open `halberd-recomp`. |
| macOS | `macOS-arm64.zip` | Extract the file, then open `HALBERD.app`. |

To make the AppImage executable, run this in its folder:

```sh
chmod +x HALBERD-*.AppImage
```

Do not open the program from inside the archive. It needs the files next to it.

HALBERD is not signed. Windows and macOS can show a warning the first time you open it.

## First start

1. Open HALBERD.
2. Select your ROM when HALBERD asks for it.

HALBERD keeps a copy of the ROM in its [data folder](saves.md#data-folder) and does not ask again.

## Update

RecompLauncher updates HALBERD. To update by hand:

1. Close HALBERD.
2. Extract the new version into a new folder.
3. If you use [Portable Mode](saves.md#portable-mode), move `portable.txt` and the `halberd-data` folder from the old
   folder to the new one.
4. Delete the old folder.

Saves and settings stay in the data folder.

## Remove

1. Copy your [saves](saves.md#back-up-a-save) if you want to keep them.
2. Delete the program's folder or file.
3. Delete the [data folder](saves.md#data-folder).
