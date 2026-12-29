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

## Install on Windows with the installer

1. Open the [Releases page](https://github.com/JR3DFUL/HALBERD/releases/latest).
2. Download the file whose name ends in `Setup.exe`, then open it.
3. Select **Install**.
4. Next to **Kirby 64: The Crystal Shards (USA)**, select **Choose**, then select your ROM.
5. Optional: add the Japanese ROM the same way. It is for [Japanese Version](enhancements.md#japanese-version).
6. Select **Play**.

| Setting | Default | Description |
| --- | --- | --- |
| Folder | `%LOCALAPPDATA%\Programs\HALBERD` | Where HALBERD goes. No administrator rights are needed. |
| Start Menu shortcut | On | Adds HALBERD and HALBERD Setup to the Start Menu. |
| Desktop shortcut | Off | Adds HALBERD to the desktop. |

**HALBERD Setup** in the Start Menu starts, updates and removes HALBERD. **ROMs** in it adds or changes a ROM.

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

HALBERD and its installer are not signed. Windows and macOS can show a warning the first time you open them.

## First start

1. Open HALBERD.
2. Select your ROM when HALBERD asks for it. If you added it in the Windows installer or in RecompLauncher, HALBERD does
   not ask.

HALBERD keeps a copy of the ROM in its [data folder](saves.md#data-folder) and does not ask again.

## Update

RecompLauncher updates HALBERD that it installed.

If you used the Windows installer, open **HALBERD Setup** from the Start Menu. It asks GitHub for the newest release each
time its window opens. When there is a newer version, select **Update**. The installer checks the download against the
checksum that GitHub gives, then replaces the program's files. HALBERD Setup does not run in the background.

To update by hand:

1. Close HALBERD.
2. Extract the new version into a new folder.
3. If you use [Portable Mode](saves.md#portable-mode), move `portable.txt` and the `halberd-data` folder from the old
   folder to the new one.
4. Delete the old folder.

Saves and settings stay in the data folder.

## Remove

If you used the Windows installer, open **HALBERD Setup** from the Start Menu, or HALBERD in the Windows list of
installed apps, and select **Remove**. Your saves, settings and mods stay, unless you select **Also delete my saves,
settings and mods**.

If you installed by hand:

1. Copy your [saves](saves.md#back-up-a-save) if you want to keep them.
2. Delete the program's folder or file.
3. Delete the [data folder](saves.md#data-folder).
