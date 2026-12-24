# Setup

This page covers the tools for mods with code and how to build the mod template.

The other mod types need only a text, image or sound editor.

## Requirements

| Tool | Used for |
| --- | --- |
| This repository | Symbols and the header `halberd_mod.h` |
| `clang` and `ld.lld` with the MIPS target | Compiling the mod |
| `RecompModTool` | Turning the compiled mod into an `.nrm` file. It is part of [N64Recomp](https://github.com/N64Recomp/N64Recomp). |
| CMake, Ninja, Git | Building `RecompModTool` |
| `zip` (Linux, macOS) | Used by `RecompModTool` |

Check that your `clang` has the MIPS target:

```sh
clang --print-targets | grep mips
```

| System | Tools |
| --- | --- |
| Debian, Ubuntu | `sudo apt install clang lld cmake ninja-build git zip` |
| Windows | [LLVM](https://github.com/llvm/llvm-project/releases), Git for Windows, and Visual Studio 2022 with "Desktop development with C++". Run the commands in Git Bash, started from an "x64 Native Tools Command Prompt for VS 2022": `"C:\Program Files\Git\bin\bash.exe"` |
| macOS | Xcode, and Homebrew's `llvm lld cmake ninja`. Apple's `clang` does not have the MIPS target. |

Only the steps on Linux are tested.

## Build RecompModTool

Do this once.

1. Clone the repository and open its folder:

   ```sh
   git clone https://github.com/JR3DFUL/HALBERD
   cd HALBERD
   ```

2. Download the dependencies:

   ```sh
   recomp/deps.sh
   ```

3. Build the tool:

   ```sh
   cmake -S third_party/N64Recomp -B build-modtool -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build-modtool --target RecompModTool
   ```

4. Set the path of the tool in every new terminal:

   ```sh
   export RECOMP_MOD_TOOL=$PWD/build-modtool/RecompModTool
   ```

## Build the mod template

The template in [`docs/mod-template`](../mod-template) starts every level with at least 20 lives.

1. Build it:

   ```sh
   sh docs/mod-template/build.sh
   ```

2. Copy `docs/mod-template/build/more_lives.nrm` into the `mods` folder of the data folder.
3. Start HALBERD.
4. Turn on **More Lives** in **Add-Ons** > **Mods**.
5. Select **Restart**.
6. Enter a level. The HUD shows 20 lives.

## Start your own mod

1. Copy `docs/mod-template` to a new folder in `docs`.
2. In `mod.toml`, change `id`, `mod_filename` and `display_name`.
3. Write your code in `mod.c`.
4. Run the `build.sh` of the new folder.

If you put the folder in another place, change the paths to `recomp` in `mod.toml` and `build.sh`.

## Test a mod

1. Copy the new `.nrm` over the old one.
2. Restart HALBERD.

HALBERD reads the code of a mod only at the start.

| Environment variable | Effect |
| --- | --- |
| `HALBERD_WARP=3-2` | The first save file you start opens stage 3-2. |
| `HALBERD_WARP=3-2@1` | The same, in the second room of the stage. |

| File | Contents |
| --- | --- |
| `halberd.log` | The mods that are on, and errors when loading them |
| `crash-report.txt` | The functions that ran at the time of a crash |

[Mod format](mod-format.md#error-messages) lists the error messages.
