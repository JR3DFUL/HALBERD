# halberd-recomp — statically recompiled Kirby 64

`recomp/` builds `halberd-recomp`, a PC version of Kirby 64: The Crystal
Shards (US) made by recompilation. When the program starts it translates the
game's MIPS code from **the player's ROM** into native code with N64Recomp's
live recompiler (well under a second), runs it on N64ModernRuntime
(libultra reimplemented on the host) with RT64 drawing the game's display
lists, and runs the game's audio microcode with a small RSP interpreter.
Function names and boundaries come from a symbol file committed here
(`symbols/`). The program itself holds nothing from the game, so it builds
without a ROM and can be shared as it is.

## Not affiliated — do not report HALBERD problems upstream

HALBERD is **not affiliated with N64Recomp, N64ModernRuntime or RT64** (nor
with Zelda64Recomp, whose application code parts of `src/` are adapted from).
**Problems with HALBERD must not be reported to those projects** — no issues,
pull requests, discussions or bug reports. Their contribution guidelines
forbid AI-generated contributions; HALBERD uses them only as pinned,
unmodified dependencies and never sends anything to their repositories. If
something in a dependency has to behave differently, the change belongs in
HALBERD's own code (`recomp/src/`), not in a patched copy of the dependency.

This recompilation is independent of any other Kirby 64 recompilation
project: every symbol name and address in `symbols/` was exported from our
own decomp (`kirby64_decomp`), which HALBERD otherwise does not use.

## License

HALBERD is GPL-3.0 (`../COPYING`). The executable links N64ModernRuntime
(GPL-3.0), RT64 (MIT) and N64Recomp's headers (MIT). Files adapted from
Zelda64Recomp (GPL-3.0) say so in their header. It also links the Recomp
Achievements library (Recomp Achievements License 1.0, whose section 2 lets a
game released under the GPL use it under the GPL; it carries rcheevos and
cJSON, both MIT).

## Build and run

    recomp/build.sh
    recomp/build/halberd-recomp /path/to/your/kirby64.z64

`build.sh` fetches the pinned dependencies (`deps.sh`), makes librashader
for the shader filters in `third_party/librashader-lib`
(`tools/librashader.sh`: a few minutes the first time; if it fails,
HALBERD is built without shader filters, with a warning) and configures and
builds with CMake + Ninja; no ROM is involved. Host packages
(Debian/Ubuntu): `cmake ninja-build clang lld python3 curl libsdl2-dev
libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev`. A Vulkan driver is
required (Mesa lavapipe works for headless testing). Windows and macOS: see
"Other platforms" below.

The program needs the ROM (US, sha1 `6cea2d46...`; `.z64`, `.v64` or `.n64`,
or a `.zip` holding one) only when it runs: it asks for it the first time
(or takes it on the command line), checks it, and keeps a copy in its data
folder. See "How the game code is made" below.

`symbols/` holds names, addresses and sizes only -- no code or data:
`kirby.us.syms.toml` (sections and functions, N64Recomp's input) and
`kirby.us.data.syms.toml` (data symbols, used by the coverage harness to
name game variables). They were exported once from our matching decomp
with `tools/export_symbols.sh`, which only maintainers ever run (it needs a
*built* `kirby64_decomp` checkout, reads it without writing to it, relinks
its objects with `--emit-relocs` into `recomp/gen/`, checks `kirby64.toml`
and the overlay table in `src/game_code.cpp` against that ELF, and dumps the
symbols with N64Recomp's `--dump-context`).

By hand:

    recomp/deps.sh                       # third_party/{N64Recomp,N64ModernRuntime,rt64}
    cmake -S recomp -B recomp/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    ninja -C recomp/build halberd-recomp

CMake options:

| option | default | meaning |
|---|---|---|
| `HALBERD_DEPS_DIR` | `../third_party` | where the pinned clones live |
| `HALBERD_WINDOWS_CONSOLE` | `OFF` | Windows: a console program instead of a windowed one |

### Portable downloads

    recomp/tools/package.py --build-dir recomp/build [--out DIR] [--appimage]

packages the program as the download for the system it runs on, the way
RecompLauncher installs recomps -- portable, no installer, no administrator
rights, nothing to build on the player's machine:

| system | file | contents |
|---|---|---|
| Windows | `HALBERD-v<ver>-Windows-x64.zip` | `halberd-recomp.exe`, `SDL2.dll`, `dxcompiler.dll`, `dxil.dll`, `librashader.dll`, `filters/` |
| Linux | `HALBERD-v<ver>-Linux-x64.tar.xz` (+ `.AppImage` of the same folder with `--appimage`, needs `mksquashfs` from squashfs-tools; no appimagetool) | `halberd-recomp`, `lib/libSDL2-2.0.so.0` (found through the binary's `$ORIGIN/lib` runpath), `lib/librashader.so`, `filters/` |
| macOS | `HALBERD-v<ver>-macOS-arm64.zip` | `HALBERD.app` (Homebrew's SDL2/SDL3 dylibs and `librashader.dylib` in `Contents/Frameworks`, `filters/` in `Contents/Resources`, ad-hoc signed without the hardened runtime, not notarized; notarizing would need the hardened runtime and the `com.apple.security.cs.allow-jit` entitlement for the live recompiler) |

each with `recomplauncher.json`, `README.txt` (`dist/README.txt`: how to
play), `COPYING` and `licenses/` at the top. `filters/` holds the shader
presets HALBERD ships (`recomp/filters`, below) and librashader runs them;
the librashader it packages is the one the build was configured with
(`-DHALBERD_LIBRASHADER`, made by `tools/librashader.sh`), and without one
the download simply has the filters off. `recomplauncher.json` is
RecompLauncher's manifest: the player picks the ROM on the launcher's setup
screen (`.z64`/`.v64`/`.n64`, checked by its cartridge ID `K4`), the
launcher starts the program with `--rom=<that file>`, and it backs up
`{data}/saves` and `{data}/settings.toml`. It validates against RecompLauncher's published schema.

Neither the ROM nor anything generated from it is part of a download: the
program recompiles the game from the player's own ROM each time it starts,
and `package.py` refuses to package a ROM file (or a leftover
`halberd-game.*` from older builds). CI runs it on all three systems (it unpacks each package and runs the
program from it). For a Linux download that runs on older distributions, build on the
oldest one to support (e.g. Ubuntu 22.04, glibc 2.35): the binary needs the
glibc it was built against or newer.

### Making a release

A release is the program alone, built without any game files; the ROM is
never involved and never uploaded anywhere. GitHub Actions builds and
publishes it (`.github/workflows/release.yml`):

1. Set the version in `src/halberd.hpp` (`kVersion`, e.g. `0.2.1`).
2. Write the release notes in `docs/releases/v0.2.1.md` (what changed;
   they become the release's text).
3. Commit both, tag that commit `v0.2.1` and push the tag
   (`git tag v0.2.1 && git push origin v0.2.1`). GitHub starts no workflow
   for a tag on a commit whose message says `[skip ci]`; then start the
   workflow by hand instead (Actions > release > Run workflow, on that
   branch, with the tag `v0.2.1`), which makes the tag on that commit.

The workflow first checks that the tag is `v` + `kVersion` and that the
notes exist (otherwise nothing is built), then runs the CI build on every
system (`recomp-host.yml`; the Linux download is built on Ubuntu 22.04, so
it runs on older distributions too) and publishes the four downloads:
`HALBERD-v<ver>-Windows-x64.zip`, `HALBERD-v<ver>-Linux-x64.tar.xz`,
`HALBERD-v<ver>-Linux-x64.AppImage` (the tarball's folder, which
RecompLauncher unpacks and starts from its `AppRun`) and
`HALBERD-v<ver>-macOS-arm64.zip`. It checks each for `recomplauncher.json`
at its top (`recomp/dist/recomplauncher.json`, byte for byte) and for no ROM
inside. A tag with a `-` (`v0.3.0-beta1`) makes a GitHub pre-release, which
RecompLauncher offers as a beta. Play-test a build with your own ROM before
tagging (CI has no ROM); the CI run of the commit has the same downloads as
artifacts.

By hand, when Actions is not an option:

1. Set `kVersion` and commit; tag that commit.
2. On each system (Windows x64, Linux x64, macOS arm64), at that tag:
   `recomp/build.sh` (or the Windows steps under "Other platforms"), then
   `recomp/tools/package.py --build-dir recomp/build` (Linux: add
   `--appimage`, which needs `mksquashfs` and fetches AppImage's pinned,
   checksum-checked runtime with curl). Play-test it with your own ROM.
   Build the Linux one on Ubuntu 22.04 (or a container of it) so it runs
   on older distributions too. Its SDL2 (2.0.20) is too old for RT64, so
   first run `sudo recomp/tools/build-sdl2.sh`, which builds SDL2 2.30.11
   (checksum-pinned) into `/usr/local`; the download then carries that SDL2.
   CI's "Ubuntu 22.04" job does the same.
3. Create a GitHub release for the tag, attach the files from
   `recomp/gen/dist/` exactly as named, and say what changed. A GitHub
   pre-release is offered as a beta by RecompLauncher.

To be listed on RecompLauncher, send in the repository at
<https://recomplauncher.com/submit>; it installs from these releases and
reads `recomplauncher.json` from each file.

### Achievements (RecompLauncher)

`src/achievements.cpp` links [Recomp Achievements](https://github.com/elripalda/RecompAchievements),
RecompLauncher's achievement system. The game's list (rules on the N64's
memory, made in RecompLauncher's List Builder) is hosted by RecompLauncher and
sent when the launcher starts the game; the library checks it once per game
update (about 30 a second; the entry of `func_80000510`, on the game thread)
and reports unlocks to the launcher over a local pipe. Rules use N64 RDRAM addresses
(`0x000000`-`0x7FFFFF`) and console byte order. Started any other way (no
`RL_SESSION`) it does nothing: no connection, no files, nothing on screen.
`RL_ACH_TEST=<list.json>` (or `1`) is the library's Test Mode for list makers:
unlocks go to the log and to `rl_achievements_test.log`. Its RetroAchievements
part is not built. The `game` it reports is `halberd`.

### Installing (Linux)

    cmake --install recomp/build --prefix ~/.local      # or /usr/local with sudo

installs `bin/halberd-recomp`, `share/doc/halberd-recomp/` (this README,
HALBERD's `COPYING`, and under `licenses/` the licences of everything linked
into the binary: N64ModernRuntime, N64Recomp, RT64 and their bundled
libraries, toml++, Recomp Achievements with rcheevos and cJSON), and a desktop entry plus icon
(`share/applications/halberd-recomp.desktop`,
`share/icons/hicolor/256x256/apps/halberd-recomp.png`; the icon is the H of
the HALBERD logo, original artwork, no game assets). The dependencies' own install rules (zstd headers
and the like) are excluded. The ROM is not installed: the program asks
every player for their own ROM at start. `recomp/tools/ci-linux.sh` checks the install step.

### Other platforms

The host builds and runs on Linux, Windows and macOS. Every change to
`recomp/` builds it on all three in CI (`.github/workflows/recomp-host.yml`)
-- no ROM -- and runs the same checks on each: `--version`,
`--check-recompiler` (the live recompiler and the RSP decoder on a blank
image: the built-in configuration and symbol file, the patches, and native
code generation on that CPU and OS), `settings.toml` written to a fresh data
directory and a broken one reported and left alone, `cmake --install`, and
`--renderer-test` on what the GPU-less runners offer:

| | Linux x86-64 | Windows x64 | macOS arm64 |
|---|---|---|---|
| CI runner | ubuntu-24.04 | windows-2022 | macos-15 |
| compiler | clang | clang-cl 19 (Visual Studio 2022) | Apple clang 17 (Xcode 16.4) |
| SDL2 | libsdl2-dev | RT64's bundled 2.26.3 | Homebrew `sdl2` (sdl2-compat 2.32 on SDL3) |
| script | `tools/ci-linux.sh` | `tools/ci-windows.sh` (Git Bash) | `tools/ci-macos.sh` |
| renderer test | Vulkan on lavapipe: passes | Vulkan on lavapipe: passes; D3D12 on WARP: comes up, then crashes | Metal on the VM's virtual GPU: comes up, then aborts |

What the two partial results mean. Windows: RT64 creates its D3D12 device
and swap chain on WARP ("Microsoft Basic Render Driver"), then the first
RDP list crashes inside D3D12Core, called from
`RT64::NativeTarget::copyFromRAM` (RT64's upload of a framebuffer read back
from RDRAM) -- RT64's D3D12 backend on WARP; Vulkan through the same HWND
draws and presents. macOS: RT64 creates its Metal device, swap chain and
pipelines on the "Apple Paravirtual device", then that virtual GPU asserts in
`sampleCountersInBuffer` ("Not implemented"), which RT64 calls for its
per-frame GPU timestamps; a real Mac's GPU implements it. Neither is HALBERD
code, and RT64 is used unmodified, so CI checks only that the API comes up
there (`D3D12:setup`, `Metal:setup` in the scripts).

**Not verified anywhere but Linux:** the game itself (CI has no ROM, so on
Windows and macOS only the recompiler check runs), any GPU (all CI is software rendering),
D3D12 or Metal drawing a frame, audio output, controllers, fullscreen,
resizing the window on macOS (Zelda64Recomp patches SDL's Metal view so it
does not resize the layer itself; HALBERD does not). If D3D12 misbehaves on
a Windows GPU, `[graphics] api = "vulkan"` selects the path CI does check.

**The game code is the same everywhere**: it is recompiled from the ROM at
start on every system by the same code (N64Recomp's live recompiler emits
x86-64 or arm64 through sljit), so there is no per-system generation step.

**Windows** (x64):

1. Visual Studio 2022 with "Desktop development with C++" (its CMake tools
   bring CMake and Ninja) and "C++ Clang tools for Windows" (clang-cl,
   lld-link), Python 3, Git for Windows.
2. In Git Bash: `recomp/deps.sh` (it enables long paths for its own git
   commands; rt64's submodules include SDL2 2.26.3 and DXC for Windows).
3. In an "x64 Native Tools Command Prompt for VS 2022", for the shader
   filters: `"C:\Program Files\Git\bin\bash.exe" recomp/tools/librashader.sh
   third_party/librashader-lib` (it names MSVC's `link.exe` for Rust, as
   Git Bash's own `link` comes first on its PATH), then:

       cmake -S recomp -B recomp\build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
             -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
             -DHALBERD_LIBRASHADER=third_party\librashader-lib\librashader.dll
       ninja -C recomp\build halberd-recomp

   `Play HALBERD.bat` does all of this by itself.

   `recomp\build\halberd-recomp.exe` needs `SDL2.dll`, `dxcompiler.dll` and
   `dxil.dll` next to it; the build copies them there and `cmake --install
   recomp\build --prefix <dir>` installs all four into `<dir>\bin` (plus
   the README and licences under `<dir>\share\doc\halberd-recomp`). For a
   newer SDL2, pass `-DSDL2_DIR=<SDL2-devel-2.x-VC>\cmake` or vcpkg's
   toolchain file with its `sdl2` port. The D3D12 Agility SDK (vcpkg
   `directx-headers`/`directx12-agility`) is not needed: plume's
   `PLUME_D3D12_AGILITY_SDK_ENABLED` is off by default and the Windows SDK's
   headers suffice. MSVC's own `cl.exe` is untried.
4. It is a windowed program: no console window opens. Started from
   Explorer or a launcher, its log goes to `halberd.log` in the data
   directory; output that is redirected (a pipe or a file, as in CI) still
   arrives there instead. `-DHALBERD_WINDOWS_CONSOLE=ON` builds a console
   program. Data directory: `%APPDATA%\halberd-recomp`. RT64 picks D3D12 and falls
   back to Vulkan if no D3D12 device can be created (`[graphics] api`
   overrides). Without a GPU, D3D12 comes up on WARP and then crashes (see
   above): choose `vulkan` with a software driver there.

`recomp/tools/ci-windows.sh` runs steps 3 and 4 from Git Bash inside such a
developer environment.

**macOS** (Apple silicon; Intel untried):

1. Xcode (Apple clang and the Metal compiler: `xcrun -sdk macosx metal`
   must work; from Xcode 26 it is a separate download, `xcodebuild
   -downloadComponent MetalToolchain`), Homebrew `cmake ninja sdl2`.
2. `recomp/build.sh`, or `recomp/deps.sh` and the CMake/Ninja commands of
   "By hand" with the default compilers (`tools/ci-macos.sh` does the same
   and packages `HALBERD.app`).
3. The result is a plain executable, `recomp/build/halberd-recomp`, linked
   against Homebrew's SDL2 -- no `.app` bundle, not signed or notarized.
   Data directory: `~/Library/Application Support/halberd-recomp`. RT64
   draws with Metal.

What the port changed in the host, for reference: `create_window`
(`src/main.cpp`) hands RT64 what N64ModernRuntime's
`ultramodern::renderer::WindowHandle` is on each platform (`SDL_Window*` on
Linux, `{HWND, thread id}` on Windows, `{NSWindow*, CAMetalLayer*}` from
`SDL_Metal_CreateView` on macOS), and `src/rt64_context.cpp` passes it on as
RT64's `Core::window`; `CMakeLists.txt` keeps the GCC-style flags for
clang-cl (`-march=nehalem` as `/clang:-march=nehalem`), defines
`RT64_SDL_WINDOW_VULKAN` only on Linux and `NOMINMAX` on Windows, and copies
the Windows DLLs.

## Dependencies

Pinned in `deps.sh` (and nowhere else), cloned with submodules into
`third_party/` (gitignored), used unmodified:

| project | commit | license |
|---|---|---|
| N64Recomp | `598ce2080004a5672d604dceadbda436045307b7` | MIT |
| N64ModernRuntime | `e4342ae030a9d94aa97a81aafd3368ed7daa74df` | GPL-3.0 |
| rt64 | `d9817c68ffd7328cd0af383af124971489366e18` | MIT |
| xBRZ (`xbrz.h`, `xbrz.cpp`, `config.h` from PPSSPP's `ext/xbrz`, checked by SHA-256) | `cff8ff8fc30f6402ce731dc8cd92848865925974` | GPL-3.0 |
| RecompAchievements (`sdk/`: the rl_achievements library, built without RetroAchievements) | `3b95f14d195a56e24cc12608d52b408398bd561a` | Recomp Achievements License 1.0, used under GPL-3.0 (its section 2); rcheevos and cJSON MIT |
| librashader's C header (`include/librashader.h`) and licence, checked by SHA-256 | `87e8a97b50516d997defeaa168173dcd185d4022` (0.12.0) | MIT (header); the library MPL-2.0 or GPL-3.0 |

The librashader library itself (the shader filters' runtime, loaded when
the program runs, never linked) is `tools/librashader.sh`'s: it builds the
same 0.12.0 from source on Linux and Windows (its C API with the Vulkan
runtime, plus Direct3D 12 on Windows, by a pinned Rust 1.88.0 that
rustup-init, pinned by SHA-256, installs in its work folder; a few minutes,
about 1.5 GB while it runs, then only the library is kept) and takes the
release's own build on macOS (checked by SHA-256). On Windows, if that build
fails, it falls back to the release's DLL with a warning: that one also
needs `D3DX9_43.dll` from the DirectX End-User Runtime, and the menu says
so on a PC without it. `build.sh` and `Play HALBERD.bat` run it (into
`third_party/librashader-lib`), and CI caches its output per job. On
Windows its work folder is in `%TEMP%` (MSVC cannot open some crates' C
files under a deep folder), and it gives Rust MSVC's `link.exe` by its full
path (in a Visual Studio developer environment Rust takes `link.exe` from
PATH, where Git Bash puts coreutils' `link` first).

N64ModernRuntime carries its own N64Recomp submodule at the same commit
(`598ce20`); the program is built with that one: its recompiler library,
its live recompiler (`LiveRecomp`, sljit) and the reader for its
configuration and symbol files (`src/config.cpp`), all unmodified. The
standalone N64Recomp clone is only for maintainers (`tools/export_symbols.sh`
runs its command-line tool).

Why `third_party/` and not git submodules: `third_party/` is already where
`build.sh` keeps the native port's pinned dependencies, it is gitignored, and
rt64's recursive submodules are large (≈1 GB with DXC binaries); a plain
`git clone` of HALBERD stays small and `build.sh` for the native port is
unaffected.

## Layout

    .github/workflows/recomp-host.yml   CI: build + smoke test (Linux, Windows, macOS)
    recomp/
      CMakeLists.txt          runtime + RT64 + recompiler -> halberd-recomp
      cmake/embed.cmake       compiles kirby64.toml and the symbol file into the program
      build.sh, deps.sh       one-line build; dependency pins
      kirby64.toml            N64Recomp's configuration for the game
      symbols/                function and data symbols (names, addresses, sizes)
      tools/package.py        a build -> portable download (zip / tar.xz / .app)
      tools/export_symbols.sh maintainers: decomp ELF -> symbols/
      tools/ci-linux.sh       build + smoke test (what CI runs)
      tools/ci-windows.sh     the same on Windows (Git Bash, clang-cl)
      tools/ci-macos.sh       the same on macOS
      tools/coverage/         the coverage harness (needs a ROM; see below)
      dist/                   desktop entry, icon, README.txt for downloads
      src/                    the host application
        main.cpp              arguments, ROM, recomp::Configuration, SDL window
        settings.cpp          settings.toml: defaults, parsing, validation
        game_code.cpp         recompiles the game from the ROM at start; hooks
        rsp_interp.cpp        runs the audio microcode from the ROM
        game_registration.cpp the game entry for librecomp, low RDRAM at boot
        rt64_context.cpp      RT64 as ultramodern's RendererContext
        s2dex_bg_copy.cpp     G_BG_COPY of 4/8-bit images as RDP commands (see Graphics)
        frame_margins.cpp     repaints the 10-pixel margins after RT64 recreates targets
        input.cpp             keyboard/controllers -> N64 ports 1-4, hotkeys
        input_script.cpp      KIRBY_INPUT_SCRIPT
        test_pads.cpp         HALBERD_TEST_PADS (virtual controllers for tests)
        app_icon.cpp          the window icon
        audio.cpp             AI model (AI_LEN, DMA FIFO) + SDL output
        rsp_ucode.cpp         M_AUDTASK -> rsp_interp.cpp (or silent completion)
        rom.cpp, sha1.cpp     finding and checking the ROM
        rom_picker.cpp        asking for the ROM / showing errors in a window
        menu.cpp              the in-game settings menu (pages, theme, live changes)
        menu_render.cpp       draws it through RT64's render hook (ImGui backends)
      gen/                    scratch of export_symbols.sh, gitignored

## How the game code is made

Every time the program starts, after it has checked the ROM
(`src/game_code.cpp`):

1. `kirby64.toml` and `symbols/kirby.us.syms.toml`, compiled into the
   program, are written to `<data dir>/cache/gamecode/` (N64Recomp's
   readers take files) and read with N64Recomp's own code: the sections and
   functions, then the configuration (stubs, ignored functions, instruction
   patches).
2. The libultra functions N64ModernRuntime implements (osContInit,
   osEeprom*, osSpTask*, osVi*, ...; the list is in `game_code.cpp`) become
   two-instruction stubs whose entry hook calls the runtime's
   `<name>_recomp`, which is what N64Recomp's C output calls for them.
3. A first pass with N64Recomp's C generator (into nothing) finds the
   "static" functions -- code only reached by a `jal` into a section's
   unnamed code -- and adds them, as N64Recomp's command-line tool does.
4. N64Recomp's live recompiler turns every function into native code in
   memory (sljit: x86-64 or arm64). For the whole game this takes well
   under a second: 6548 functions, about 9 MB of code.
5. The section table it yields goes to librecomp, the same table N64Recomp's
   C output would have, and the game starts at its entrypoint
   (`EntryPoint`, VRAM `0x80000400`, ROM `0x1000`; the ROM header says
   `0x80100400` and CIC-6103 boot code subtracts 0x100000).

Where the game needs the program (none of this is C text, which the live
recompiler cannot run):

- **entry hooks** (`kEntryHooks`): `dma_overlay_load` registers the
  overlays with librecomp (see `kirby64.toml`); `game_tick` hands the RDRAM
  pointer to the test aids;
- **wraps** (`kWraps`): the `HALBERD_WARP` test aid replaces the planet
  select and the planet map when it is on;
- **hook functions** (`kHookFuncs`, at `0x80F00000 + 8n`): small functions
  added to the recompiled code, reached by `jal`s that instruction patches
  in `kirby64.toml` put in the game: `auThreadMain`'s two AI_LEN reads
  (served by the host's AI model, see "Audio"), yields in three busy-wait
  loops, and the `HALBERD_WARP=state:<n>` aid in `game_tick`.

`tamper_check_ovl20`, `check_sp_imem`, `check_sp_dmem` and the debugger
putchar `func_800A4414` are stubbed (reasons in `kirby64.toml`).
`func_800F88A0` (a copier check reading RDRAM 0x200 through KSEG1) runs
unpatched: before the entrypoint the host puts back what IPL3 leaves in low
RDRAM and maps a read-only KSEG1 view of that page
(`halberd_boot_low_rdram`, `src/game_registration.cpp`).

**Two things the live recompiler needs around it.** A stub that N64Recomp
marks `stubbed` gets no return instruction from the live recompiler (its C
output simply ends the C function), so stubs here are functions whose body
is `jr $ra; nop`. And recompiled code has no unwind tables, while
ultramodern ends a game thread by throwing a C++ exception from inside a
libultra call: every game thread starts in `halberd_thread_entry()`, a host
function that marks a jump point (osCreateThread is given it instead of the
game's entry function), every libultra call from the game goes through
`halberd_run_hook()`, which catches the exception, jumps back to that point
over the recompiled frames, and throws it again from there for ultramodern
to catch as usual.

`HALBERD_PERF_MAP=1` (Linux) writes `/tmp/perf-<pid>.map` so `perf` and
debuggers can name the recompiled functions. `--check-recompiler` runs all
of this on a blank image, without a ROM (CI does, on every system).

The export, event and manual-patch tables N64Recomp emits with
`allow_exports` are not used: there is no mod support.

**Game registration** (`src/game_registration.cpp`, `make_game_entry`):
game id `kirby64.n64.us.1.0`, save type **EEPROM 16 Kbit** (`Eep16k`:
`src/ovl1/save_file.c` writes its 0x58-byte files, via the `osEeprom*` calls
in `src/main/contpad.c`, at blocks 2, 13, 24 and backups at 130, 141, 152
(`D_800D5150`/`D_800D5157`), beyond the 64 blocks of a 4 Kbit part), no
mods, ROM hash computed at run time from the sha1-verified ROM.

## Graphics

RT64 interprets the game's F3DEX2/L3DEX2/S2DEX2 display lists. Before each
task, `send_dl()` (`src/rt64_context.cpp`) runs two host-side passes over
the task's display list in RDRAM; both only replace an 8-byte command with a
`G_DL` into a list HALBERD builds above the game's 8 MB of RDRAM (RT64 reads
display lists synchronously, so these lists are only needed during the
call):

- `s2dex_bg_copy.cpp`: RT64's S2DEX `G_BG_COPY` sets the tile line to
  `imageW >> (2 + siz)`, right only for 16-bit images, drops rows left over
  after its 3-row slices and ignores `imageX`/`imageY`. The storybook
  border of every cutscene (ovl6 `func_80154938_ovl6`, a 304x220 CI8
  image) came out as colour streaks because of it. Each `G_BG_COPY` with a
  4/8-bit (or a scrolled 16-bit) image is replaced by TMEM-sized bands of
  `LoadTile` + copy-mode `TEXRECT`s. Plain 16-bit copies (the in-level
  lives counter) stay with RT64. `HALBERD_RT64_BGCOPY=1` disables the pass.
- `frame_margins.cpp`: the game never draws the outer 10 pixels of its
  320x240 frame (all its scissors stop 10 pixels short of every edge; the
  margins are black from a CPU fill at scene start). RT64 recreates its
  render targets, contents undefined, when the window changes size or a
  setting discards framebuffers; for eight frames after that the task's
  first command is preceded by fill rectangles that repaint the margins with
  the game's clear value.

Presentation: the black frame around the picture in the 960x720 window is
the game's own 10-pixel margin, not ours (the VI shows the full 320x240
framebuffer; a reference emulator shows the same margins). The game builds
its own NTSC VI mode (`src/main/sched.c`), which ultramodern passes to RT64
unchanged; `aspect_ratio = "original"` presents it at 4:3, scaled by an
integer factor with `resolution = "window"`.

## RSP (audio microcode)

Graphics tasks go to RT64 (it identifies F3DEX2/L3DEX2/S2DEX2 itself). The
only other RSP task is audio, `M_AUDTASK`, running **n_aspMain**:

| | ROM | VRAM (main) | size |
|---|---|---|---|
| text (`textbin main/n_aspMain`) | `0x39E30` | `0x80039230` | `0xC60` |
| data (`rodata main/n_aspMain`) | `0x42940` | `0x80041D40` | `0x2B0` |

rspboot loads the text at IMEM `0x080` (RSP address `0x1080`); librecomp
DMAs the data segment into DMEM at task start. `src/rsp_interp.cpp` runs
the text straight from the ROM: it decodes it once with rabbitizer, as
RSPRecomp does, and executes each instruction exactly as RSPRecomp's
translation of it would (cop0 reads of DMA/status as 0, cop0 writes as
DMAs, `break` ends the task), with librecomp's own vector unit
(`rsp_vu_impl.hpp`, the code RSPRecomp's output calls). Checked against
RSPRecomp's compiled output on 4000+ real audio tasks of a stage 1-1 run:
RDRAM, DMEM and exit reason identical for every one. A task interprets in
well under a millisecond.

Without a ROM (`--renderer-test`) audio tasks complete immediately and
silence of the right length is queued, so the game's audio thread keeps its
timing.

## Audio

`auThreadMain` sizes each buffer from the AI_LEN register, read right after
the retrace: `((3*F - prev1 - prev2 - AI_LEN/4 + 92) / 184) * 184 + 184`
frames (F = 534 at the game's 32 kHz). On the console AI_LEN holds the bytes
left in the DMA that is playing, so the loop settles at about 184 frames left
per retrace and buffers of 552/368 frames. `src/audio.cpp` models that AI: a
two-entry DMA FIFO (`osAiSetNextBuffer` refused when full), AI_LEN = what is
left of the playing buffer (8-byte units, 18 bits), and a clock that steps one
VI per retrace the audio thread takes (so host scheduling jitter never
reaches the game) but never lags ultramodern's VI count by more than two VIs
(retraces lost under load are played through, as by the console's DAC). The
game never calls `osAiGetLength`; ultramodern's would report the host's whole
output queue, which is what drove the sizing negative before.

Everything the AI accepts goes, in order, to a ring at the AI rate that the
SDL device (callback mode, 480-frame period) reads through a windowed-sinc
resampler, keeping 40 ms queued: silence until 40 ms are queued at start and
after an underrun, a rate trim of at most ±0.5% from the averaged level for
device-vs-VI clock drift, and any excess over 190 ms skipped.

For checking audio: `HALBERD_AUDIO_LOG=<file.csv>` (one line per buffer: AI
state, ring level, trim, underruns), `HALBERD_AUDIO_DUMP_AI=<file>` (the AI
stream, s16le stereo at 32 kHz: what the console's DAC would play) and
`HALBERD_AUDIO_DUMP_OUT=<file>` (the SDL callback's output, f32le stereo at
the device rate). `SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE=<file>` records the
same output, but SDL's disk driver paces itself with `SDL_Delay` and runs about
2% slower than real time, so its recordings show the rate trim at its limit
and occasional skips that a real device does not cause.

## Running

ROM lookup order: the command-line argument (`ROM` or `--rom ROM`);
`$KIRBY_ROM`; `baserom.us.z64`, `kirby64.us.z64`, `kirby64.z64`, … next to
the binary, then in the working directory; the copy librecomp stored in the
data directory on an earlier run. `.z64`, `.v64` and `.n64` byte orders are
accepted, also inside a `.zip` (the first entry that is an N64 image; it is
unpacked into the data directory for librecomp to store, then removed); the
sha1 must be `6cea2d46b929a3bb347b060a77fccc83526fb855`. If
none of these is a usable ROM, a window says why and offers a file dialog
("Choose ROM..."); the chosen file is checked the same way, and once it is
good librecomp keeps its copy in the data directory, so later starts do not
ask. Startup errors (no window, renderer setup failed) are shown in a window
too. Both stay off in unattended runs (`KIRBY_INPUT_SCRIPT`,
`HALBERD_TEST_PADS`, `--quit-after-frames`, or `HALBERD_NO_DIALOGS=1`), which
just exit with code 2.

Data directory (stored ROM, `saves/`, `settings.toml`): `--data-dir`,
`$HALBERD_DATA_DIR`, `$RECOMPLAUNCHER_DATA` (set by RecompLauncher),
`halberd-data/` next to the program if a `portable.txt` is there,
`$XDG_DATA_HOME/halberd-recomp`, or `~/.local/share/halberd-recomp` (on
Windows `%APPDATA%\halberd-recomp`, on macOS `~/Library/Application
Support/halberd-recomp`).

Options: `--help`, `--version`, `--rom ROM`, `--renderer-test[=SECONDS]` (no ROM: window
+ RT64 only), `--check-recompiler` (no ROM: the live recompiler on a blank
image), `--quit-after-frames N` (`$HALBERD_QUIT_AFTER_FRAMES`),
`--data-dir DIR`, `--settings FILE` (another settings file; created with the
defaults if missing), `--fullscreen` / `--windowed` (override the setting
for one run). Exit codes: 0 ok, 1 renderer failed, 2 usage or ROM error,
3 the game code could not be recompiled, 4 a KIRBY_INPUT_SCRIPT wait step
timed out.

If HALBERD crashes, it writes `crash-report.txt` in the data directory (what
happened, then the log) and opens it in a text window (Notepad, TextEdit,
the desktop's editor) so it can be copied into a bug report. On Windows,
when started from `Play HALBERD.bat`, the .bat makes that report instead,
from outside the game, whenever the game ends with a nonzero exit code (a
crashed process cannot be trusted to write it); the game's own crash
handler only adds the crash line, the thread's name and a scan of its stack
to `halberd.log`, without touching the heap. The .bat names the program
addresses in it with `llvm-symbolizer` (installed with clang) and the
`halberd-recomp.pdb` the Windows build makes. On Windows the log also gets
a line for every C++ exception thrown (an uncaught one ends the program
through `abort()`, which cannot say what it was), and on every platform a
line a minute with the memory in use. `HALBERD_TEST_CRASH=1` crashes on
purpose, to check this.

The log goes to standard output. When there is nowhere for it to go (a
windowed Windows build started from Explorer or a launcher, a macOS app
started from Finder, any program whose output is `/dev/null`) it goes to
`halberd.log` in the data directory instead; the two runs before keep
theirs as `halberd.1.log` and `halberd.2.log`. Under RecompLauncher
(`RECOMPLAUNCHER=1`) it always goes there, since the launcher's crash
report sends the newest `.log` from the data folder. In RecompLauncher's
Big Picture mode (`RECOMPLAUNCHER_MODE=bigpicture`) HALBERD starts
fullscreen unless `--windowed` is given.

The window is titled "Kirby 64 (HALBERD recomp)", with the X11 WM_CLASS /
Wayland app id `halberd-recomp` (matching the installed desktop entry) and a
generated icon.

### Settings

`settings.toml` in the data directory is written with every setting, its
default and a comment the first time halberd-recomp runs; edit it while the
game is closed (it is read once, at startup), delete a line or the whole file
to get defaults back. Problems are printed at startup with the line number,
and the setting keeps its default: a value of the wrong type or out of range,
an unknown name for a choice, key or controller input, an unknown section or
key (so typos show up), or a file that is not valid TOML at all (then every
setting is default and the file is left alone). The startup log ends with a
one-line summary of the settings in effect.

| section | settings |
|---|---|
| `[window]` | `width`, `height` (960x720); `fullscreen` (false; borderless at desktop resolution); `vsync` (true) |
| `[graphics]` | RT64's user options: `api` (`auto`/`vulkan`/`d3d12`/`metal`); `resolution` (`original` (default): 240 lines, `window`: smallest multiple of 240 lines covering the window, `manual`: 240 x `resolution_scale`, 1-32); `supersampling` (1-8, with `original`/`manual`); `msaa` (`none`/`2x`/`4x`/`8x`); `aspect_ratio` (`original` 4:3, `expand` = widescreen, `manual` = `aspect_ratio_target`, a number or `"16:9"`); `filtering` (`pixel_scaling`/`linear`/`nearest`); `upscale_2d` (`scaled_only`/`all`/`original`); `texture_filter` (`n64` three-point / `bilinear` / `nearest`; older files' `three_point_filtering` still works); `texture_filter_2d` (`same` / `nearest` / `game`, for 2D images); `sharp_distant_textures` (true: RT64's texture LOD scaling); `texture_filter_preset` (the 2D texture filter: `""` off, `"xbrz-cpu"`: xBRZ on the CPU, `texture_upscale` (2-6) times larger, `"pixel-1"` / `"pixel-2"` / `"pixel-4"`: Pixelated 1:1, 1/2 or 1/4 on the CPU (`"pixel-8"` / `"pixel-16"` of 0.2.1 load as `"pixel-4"`), or a shader preset's path in `filters/texture`, e.g. `"scalefx.slangp"`, run at the preset's own scale; each texture is enlarged the first time it is drawn, through RT64's texture dump and replacements, and kept in `cache/textures/<filter>/` in the data directory (before 0.2.1: `textures/`, which can be deleted), so later sessions load them at once; older files' `texture_upscale` = 2-6 without this key mean `"xbrz-cpu"`; `src/texture_upscale.cpp`, Shader filters below); `screen_filter_preset` (a shader preset from `filters/screen` run on the finished picture every frame, e.g. `"crt-geom.slangp"`, `""` off; a value that is not in its own folder is looked for in the other one; below); `refresh_rate` (`original`/`display`/`manual` + `refresh_rate_target`; above 30/60 RT64 generates in-between frames, except in cutscenes: they redraw only part of the picture each frame, so in-between frames flashed black there, and RT64 is set to `original` meanwhile: above it, it rebuilds matched matrices even with no in-between frame, which made the glow around Ripple Star a flashing white sheet in the opening; the planet select goes without them for the one frame where its camera and its space jump together, a move on from planet 1 after 7; `src/interp_guard.cpp`); `color_format` (`auto`/`standard`/`high`); `display_buffering` (`triple`/`double`); `show_fps` (false: a corner counter of pictures shown per second, and a log line every ten seconds, below); `path_tracing` (false: path traced sun and sky light over the game's picture, below) |
| `[audio]` | `volume` (0-100, default 100) |
| `[enhancements]` | `remove_black_border` (false) |
| `[mods]` | `<id> = true/false` per mod, see Mods; a mod's options are in `mod_config/<id>.json` |
| `[cheats]` | `<file name> = true/false` per cheat (`<file name>-<cheat>` in a file of several), see Cheats; `[cheat_values]` has the value picked for one |
| `[input]` | `keyboard_port` (1-4, 0 = no keyboard; 1); `connected_ports` (`"auto"` or 1-4; see Controllers) |
| `[keyboard]` | one list of SDL key names per N64 control: `a b z start l r dpad_up dpad_down dpad_left dpad_right c_up c_down c_left c_right stick_up stick_down stick_left stick_right`, e.g. `start = ["Return", "Space"]` |
| `[controller]` | the same controls as SDL game-controller names (`"a"`, `"start"`, `"leftshoulder"`, `"lefttrigger"`, `"righty-"`, ...); `stick` (`left`/`right`/`none`); `deadzone` (0.12, radial, rescaled); `axis_threshold` (0.5, for triggers and stick directions bound to buttons); `rumble` (0-100); `stick_as_dpad` (true: the stick also presses the D-pad directions past half way) |
| `[hotkeys]` | `fullscreen` (`["F11", "Alt+Return"]`), `quit` (`["Ctrl+Q"]`); modifiers `Ctrl+ Alt+ Shift+ Gui+` |

Not exposed: RT64's extended-display-list aspect setting (`extAspectRatio`;
Kirby 64 does not use RT64's extended GBI, so it would do nothing), present
wait and hardware resolve (driver workarounds; `HALBERD_RT64_PRESENT_WAIT=on`
or `off` overrides RT64's choice of present wait, for frame pacing tests), developer mode
(`HALBERD_RT64_DEVELOPER=1`). With `aspect_ratio = "expand"` RT64 widens the
3D view, but the game's full-screen 2D images (title screen, menus) are
stretched to the window (`original` keeps them 4:3). After the window
changes shape, the host repaints the margins for a few frames
(`src/frame_margins.cpp`), so no leftover pixels remain beside the picture;
a storybook cutscene border that is on screen during the resize is not
redrawn until the next cutscene.

RT64 presents each frame as soon as its display list is drawn (its early
present, which ultramodern turned on for every game until the runtime
pinned here), and each task first tells RT64 the game's frame rate (its
extended GBI's `G_EX_SETREFRESHRATE`, 60 over the median number of VIs the
last seven pictures were shown; `send_dl`). Before, RT64 presented from
the VI updates, which reach the renderer thread unordered with the game's
tasks, and found the game's rate itself only while the last three frames
had the same length: whenever the renderer thread ran behind (RT64 holds
it while its queues are full), a frame came a VI late or was counted
twice, and for several frames RT64 generated fewer in-between frames than
the frame rate setting asks for, or none. The frame rate cannot pass the
display's refresh rate (RT64 caps its target there). With `show_fps` on,
the log gets a line every ten seconds: pictures presented per second, the
game's frames per second and the share shown the usual number of VIs,
and RT64's game rate, target and display rate (target 0 while a cutscene
plays: RT64 at `original`, above).

### Path tracing

RT64's own path tracer is not in its public code, so HALBERD has one
(`[graphics] path_tracing`, Graphics > Renderer > Path tracing; any GPU, no
ray tracing hardware needed). Each frame `src/path_trace_capture.cpp` walks
the game's display lists as the RSP would (F3DEX2, S2DEX2) and rebuilds the
3D scene in world space: geometry, textures with the combiner baked in, the
camera, which pixels 2D is drawn over, the game's light, the colour of the
backdrop drawn behind the scene, and where each vertex was the frame before
(each vertex load is matched with the same load of the last frame).
`src/path_trace_render.cpp` builds a BVH of it on a thread of its own and,
on RT64's present thread, traces it in compute shaders
(`shaders/PathTrace*.hlsl`, compiled with RT64's own shader build: SPIR-V,
DXIL on Windows, Metal on macOS) on a queue of its own: per pixel one path,
a soft shadow ray toward the sun and a ray that finds the sky or the surface
light bounces off (lit by the sun, with its own shadow ray, and by ambient
light), accumulated over frames (moving characters keep their history: it
follows their vertices) and filtered.

The light is put together as the legacy RT64 (DarioSamo's path tracer that
sm64rt uses) lights a level, in the picture's own units: the sun (the hue of
the game's light, warmed), an eye light, unshadowed ambient, the sky's light
(the backdrop's colour) and the bounce. Every surface gets all of it,
characters too. RT64's picture is multiplied by that light; a vertex colour
stays part of the surface's colour, while on surfaces the game lights itself
(characters, much of the scenery) the game's lighting is first divided out
and replaced by the same lights without their direction (as sm64rt does with
the N64 lights). The game's round shadows under characters (dark
see-through layers) are taken back off, the traced shadows standing in for
them. Each pixel of the picture is matched with the traced pixels that saw
the same surface (its own ray is tested against their triangles), so the
light keeps the picture's edges at a lower internal resolution, and is
carried to RT64's in-between frames through the camera between the last two
frames (the user's frame rate stays in effect; tracing runs once a game
frame). 2D and the backdrop are left as drawn; it lines up with the picture
in every aspect and border setting. It keeps itself within a GPU budget
(`HALBERD_PT_BUDGET_MS`, 4 ms) by lowering its internal resolution (0.66,
0.5 by default, 0.4, 0.33 of the 3D area; each step is logged).

Knobs (environment): `HALBERD_PT_STATS=1` (times per stage, pictures per
second), `HALBERD_PT_SCALE` (fixed internal resolution), the look:
`HALBERD_PT_SUN` (0.8), `HALBERD_PT_SUN_RADIUS` (degrees, 4),
`HALBERD_PT_AMBIENT` (0.2), `HALBERD_PT_EYE` (0.1), `HALBERD_PT_SKY` (0.35),
`HALBERD_PT_SKY_TINT` (0.3), `HALBERD_PT_TINT` (0.15), `HALBERD_PT_BOUNCE`
(0.5), `HALBERD_PT_BOUNCE_AMBIENT` (0.3), `HALBERD_PT_EXPOSURE` (0.95),
`HALBERD_PT_CURVE` (1.3, an exponent on the light: contrast),
`HALBERD_PT_HIGHLIGHTS` (0.5, how much brightening above the picture is
kept), `HALBERD_PT_FLOOR`, `HALBERD_PT_MAX` (2), `HALBERD_PT_LAYERS=0`
(keep the game's round shadows);
`HALBERD_PT_UPSAMPLE=0` (plain bilinear), `HALBERD_PT_DEBUG=1..13` (views:
1 albedo, 2 normals, 3 factor, 4 sun, 5 indirect, 6 depth, 7 unfiltered,
8 albedo over the picture, 9 left half lit, 10 colour factor, 11 moving /
lit / static, 12 light, 13 albedo x light).

### Shader filters

Graphics > Textures has RetroArch's "slang" shader presets (`.slangp`, as
in [libretro/slang-shaders](https://github.com/libretro/slang-shaders)) as
two filters (`src/shader_filters.cpp`, `src/texture_upscale.cpp`), run by
[librashader](https://github.com/SnowflakePowered/librashader) 0.12.0,
which HALBERD loads when it runs (next to the program: `lib/` on Linux, the
`.exe`'s folder on Windows, `Contents/Frameworks` in the macOS app; else a
system install, e.g. the distributions' `librashader` packages; or
`HALBERD_LIBRASHADER=<file>`):

- **Screen Filter** (`screen_filter_preset`): every picture RT64 presents,
  in-between frames and widescreen included, before the menu and the FPS
  counter are drawn. A draw (`shaders/FilterSource*.hlsl`) takes the
  game's pixels back out of the swap chain image at RT64's internal
  resolution (240 lines at Resolution 240p (Original), which suits CRT and
  LCD presets best; the swap chain image is copied first on Direct3D 12,
  where it can only be a copy source), the way RetroArch hands a core's
  frame to a preset, and librashader draws the preset from it over the
  picture's place in the window (the rest black). Filter chains are made
  on a thread of their own (librashader's deferred creation, its GPU work
  on a queue of ours), so choosing one never stalls the picture.
- **2D Texture Filter** (`texture_filter_preset`): besides the presets, two
  built-in filters made on the CPU, which work on every graphics API and
  without librashader: xBRZ (CPU), and Pixelated 1:1, 1/2 and 1/4
  (`pixel-<N>`): each N x N block of a texture (from texel 0; at the edges
  what is left, at most the whole texture) becomes its centre texel, no
  average, so cut-out edges stay sharp. On a clamped axis the first and
  last blocks take the edge texel instead, since the RDP repeats it past
  the edge: Kirby's face is one clamped 32x32 texture stretched over his
  body, and a blush texel there drew a line around him. Then nearest
  neighbour 8 times
  larger (1:1) or 4 times (the rest), so RT64's filtering of the result
  hardly softens the blocks. 1:1 looks like 3D Textures: Nearest (Sharp)
  whatever that setting is. A preset works like xBRZ (CPU), but each
  dumped texture goes through the preset on RT64's device (a queue of its
  own) at the preset's scale (its passes' `source` scales multiplied; one
  that ends at the output's size runs at 4x), with 6 texels of neighbours
  around it as its wrap/mirror/clamp mode gives them. Presets
  mostly ignore alpha: a texture with see-through texels is run twice, on
  its colours (spread into the see-through texels first, so no dark fringe
  is pulled in) and on its alpha as grey. One cache per filter
  (`cache/textures/xbrz<N>`, `pixel-<N>-v2` (`pixel-<N>` had the streaks),
  `<name>-<hash of the preset>`); a new one starts with an empty
  `rt64.json`, without which RT64 replaced only the textures in use while
  it was made, until the next start. **Clear Filter Cache** (next to
  Filters Folder, with the size of `cache/textures`, measured when the
  menu opens) deletes all of it and the older `textures/` folder: RT64
  lets go of the pack, the worker waits, the dump goes on the display-list
  thread (where RT64 writes it) with RT64's set of dumped textures, and a
  filter that is on makes again what is drawn next.

Presets come from `filters/` next to the program (shipped, replaced on
updates) and `filters/` in the data directory (the player's own; the
Filters Folder button opens it). Each list has its own subfolder in both:
`texture/` for the 2D Texture Filter, `screen/` for the Screen Filter, so a
CRT effect is never offered for textures. The menu lists every `.slangp` in
a list's two folders by name (the player's marked `*`), looked for again
each time the list opens. Shipped (`recomp/filters`; the shaders in
`shaders/`, each with its licence at its top and in `LICENSES.txt`):
texture: ScaleFX (MIT), xBRZ 4x and xBRZ Freescale (MIT + xBRZ's GPL-3.0);
screen: CRT Geom (GPL-2.0-or-later), CRT Lottes (public domain), LCD Grid
(zfast_lcd, GPL-2.0-or-later), ScaleFX and xBRZ Freescale. The presets and
the pass-through shader are HALBERD's own. Without librashader the menu
says how to get it (run the one-click again, or use a release download). A preset that does not load or fails is turned off with a
log line (librashader's compiler message) and a note under its menu row;
the game carries on. Vulkan and Direct3D 12 (Direct3D 12 untested: no
GPU here); not on Metal yet (the drawable cannot be read back; the menu
says so), where xBRZ (CPU) still works. `--check-filters` loads
librashader and reads every shipped preset (CI).

### Mods

Everything that changes the game beyond its picture is a mod: a folder (or
an `.nrm` file) in the data directory's `mods` with a `mod.json`,
N64ModernRuntime's manifest. The menu's Mods page lists them; each is
switched on or off by itself and shows its options (the manifest's
`config_schema`) while it is on. `src/mods.cpp`.

HALBERD's own -- co-op, Kirby tweaks, the crystal tracker, Boss Battles
Extended, Back to Main Menu -- are in
`recomp/mods`, one folder each, and are put in the player's mods folder at
startup. What they do is built into the program (hooks in the live-recompiled
code, `src/game_code.cpp`), so their switches and options are copied into the
settings that code reads, and they change while the game runs.

A mod with game code (`docs/mod-template` is a small one) hooks or replaces
the game's functions by the names in `symbols/`; it is loaded at startup, so
switching it takes a restart. Functions HALBERD hooks can be hooked too: a
mod changes the function's body, and HALBERD's hook runs around it
(`game_code_offer_to_mods`). libultra functions, and the few HALBERD leaves
out, cannot. A mod that fails to load is switched off with its reason on the
page, and the game starts without it. ROM patches (`patch.bps`) are not
supported yet.

- Kirby Tweaks. Max Health (1-6): Kirby's health is held to it as it changes
  (`change_kirby_hp`) and as a level starts. Speed (1.0-3.0, default 1.5): Kirby's movement tick (`func_800B531C`) stores each frame's speed
  along the path (his own plus any push) at 0x800B54C8 and moves him by it,
  then puts his own speed back; the hook stores it multiplied. So he covers
  that many times the ground per frame (walking, running, flying), with his
  acceleration, top speed and animations as they were, and nothing else in
  the game speeds up. The same spot as Kaze Emanuar's double-speed
  GameShark code (`810B54C8 4608 / 810B54CA 4200 / 810B54D4 E428 /
  810B54D6 64D0`), at any multiple. Measured in 1-1: 197.5 units in 90 VIs
  of holding right at 1x, 395.0 at 2x. (Older files with only
  `kirby_speed` other than 1.0 have it on.) Infinite flight
  (`infinite_flight`, false): puffed-up Kirby's per-frame action
  (`func_80170D88_ovl3`) counts `gKirbyState.floatTimer` down from 0xF0
  (straining under 0x5B, a tired flap at 0x3C, the air let out at 0); an
  entry hook sets it back to 0xF0 each time, so he flies until told
  otherwise. Every Kirby in co-op too (their states are swapped in while
  theirs runs). Measured in 1-1 over 7 seconds of flight: 0xEF throughout,
  against 0xD1 down to 0x09 without it.
- Widescreen (`aspect_ratio` in `[graphics]`: `expand` matches the window,
  `manual` the `aspect_ratio_target` shape). The game decides what to spawn
  and what is on screen from its own view x projection matrix
  (`D_800D6ED0`, built in `func_800F6830`; used by the spawner
  `func_800F7578` and the on-screen tests `func_800A4F48` /
  `func_800A509C`), with the camera's 4:3 aspect; RT64 widens only the
  picture, so enemies in the extra width would stand still and things
  behind Kirby be removed while still in view. With widescreen on, the hook
  at the `HS64_PerspectiveF` call (0x800F68F0) widens that matrix's aspect
  by the same factor RT64 widens the picture (`halberd::widescreen_factor`).
  What is drawn still comes from the camera's own matrix. In a 16:9 window
  its X scale is 0.75x the original (1.395 vs 1.860), and an entity that
  without it was removed once it left the 4:3 area behind Kirby stays until
  it leaves the picture. A level's sky (`func_80100790`: layers of texture
  rectangles across the screen) is one RT64 stretches to the wider picture,
  which made it wider than the world and slide faster than it as the
  camera turned; while it is drawn, each layer that spans the screen is
  squeezed by the same factor (its x scale and position, around the
  middle), so after the stretch it is its own size and reaches the sides.
  Above the game's frame rate the sky is drawn otherwise: RT64 never
  interpolates texture rectangles, so between game frames the sky stood
  still while the world moved, and jittered against it at 30 Hz as the
  camera tilted or turned. So with `refresh_rate` above `original` each
  layer's rectangles are drawn as triangles (F3DEX2, an orthographic
  projection, `G_TP_PERSP`) under one matrix in an RT64 matrix group, its
  offset kept continuous across the game's wraps: RT64 moves the layer
  smoothly between frames. The game draws the layers a margin past the
  sky's rect (in widescreen, out to the widened sides, at their own size)
  and the RDP scissor keeps the rect (`game_code.cpp`, `sky::draw`). A
  triangle's texture coordinate only reaches +-1024 texels, which a
  half-scale layer's row passes at 21:9 and wider (1-1's clouds); such a
  row was left as the game drew it, a margin too low, and the top of the
  sky broke up. It is now cut into several quads, each moved back by whole
  periods of its tile's wrap. The 2D effects (`func_8009E8F4`: stars,
  sparkles, dust, the inhale's gusts, as raw texture rectangles) were
  dropped once their centre left the 4:3 projection and cut at the 4:3
  scissor, since texture rectangles cannot go left of 0 and RT64 keeps a
  small one's scissor at 4:3. While they are drawn, a camera across the
  screen has its projection and viewport widened by the widescreen factor
  (positions unchanged) and its viewport moved right, and afterwards the
  rectangles become RT64's extended ones (signed), moved back, drawn
  with the scissor stretched to the picture (`particles::around_draw`).
  Menus are widescreen too: RT64 widens their 3D (planet select, the
  stage select's book and cast, game over), and their 2D backdrops, all
  S2DEX2 `G_BG_1CYC` pictures laid out for 4:3, are drawn at 4:3 with the
  picture's own columns continued past each side: the title's
  checkerboard and the stage select's tiles repeat their period, the
  file select's cork and the ovl5 menus' paper (Theater, Settings,
  Mini-Games...) are mirrored from plain strips at their edges, as texture
  rectangles RT64 stretches with their texel steps grown to match
  (`src/menu_widescreen.cpp`). Before, RT64 stretched a backdrop that
  spans the frame (the title's logo, the cork board) and left the others
  at 4:3, with the 3D scene beside the stage select's tiles.
  Story cutscenes and Theater movies keep their movie at 4:3 and extend
  their border the same way (it is a `G_BG_COPY`, which `fix_bg_copy`
  then turns into texture rectangles): each viewport in a cutscene gets an
  extended origin, so RT64 does not widen the movie's 3D, and the movie
  window's fill rectangles (black and depth), which RT64 clears as wide as
  their framebuffer pair's scissor, come after one pixel under the whole
  frame's scissor. The commands replaced in the game's lists are put back
  before the next task (one of the viewports is in a list built once).
  Older files' `menus_4_3` and `cutscenes_4_3` are ignored. In the
  credits a drawing that touches one side of the frame and does not reach
  the other (the "Project K-64" card) is moved out to the widened side.
  A see-through picture drawn in blocks (`src/s2dex_bg_copy.cpp`) is blended by its
  alpha: cut out at one threshold, upscaled 2D had a pale, jagged rim.
- Remove black border (`remove_black_border`): the game never draws the
  outer 10 pixels of its frame (its scissor is 10..310 x 10..230), so the
  picture has a black frame inside the framebuffer, which RT64's own
  border option (for borders the VI makes) cannot remove. `src/border_zoom.cpp`
  scales each task aimed at the screen by 16/15 (viewports, scissors, fill
  and texture rectangles, S2DEX objects and backgrounds; every `G_BG_COPY`
  is first turned into texture rectangles by `fix_bg_copy`), which fills
  the width and the top; the game's framebuffers are only 230 rows (one
  straight after the other), so nothing is drawn below row 230 and the
  picture RT64 shows is cut to the top 228 rows instead, through the VI
  registers RT64 is given (`update_vi_shadow`). RT64 then takes 320 x 228
  as the game's shape: at 4:3 the picture is slightly wider than 4:3, and
  widened it fills the window. Game memory is never changed: the lists
  that need a change are copied, with every list on the way to them, above
  the game's 8 MB, and RT64 is given the copy (ultramodern tells the game
  its task is done before RT64 reads it, so the game may be reusing that
  memory). The depth buffer is also moved there: the game places its own
  10 rows early (`zBuffer = D_8012EB00 - 0x1900`), over live variables
  (gKirbyState, the collision lists) in the rows it never draws, and RT64
  writes depth back to RDRAM.
- Crystal tracker (`crystal_tracker`, default false): in a level with
  crystal shards, the HUD's lives box is made shorter, just holding the
  lives at 4/5 size, and the level's three shards sit under it on the
  HUD's band as purple diamonds, as the stage select's sketchbook bookmark
  draws them: one the game has recorded is a filled diamond in four
  shaded facets lit from the top left, with an outline and a glint, the
  others outlines (`src/crystal_tracker.cpp`, around `draw_kirby_lives`).
  The HUD picture (320 x 48, drawn at line 182) ends six lines under the
  box and the frame's last ten lines belong to the next framebuffer, so the
  room comes from the box: it is rebuilt each frame from the theme's own
  picture (`D_800D52FC[theme]`, read from the ROM) with its bottom edge
  moved up and the band behind it filled in under it (each theme's box and
  band measured from its picture). The lives are the theme's digit pictures
  area-averaged, and the diamonds are rendered from their shape at 36
  samples a pixel, so both have the soft edges of the game's own pictures;
  in widescreen, which stretches the HUD picture, the diamonds are drawn
  that much narrower to stay diamonds. The record is
  `D_800D6BC8[world * 4 + stage]` (bit i, shard i), which `func_800B9CB4`
  sets the moment a shard is picked up, so the tracker follows at once; a
  world's boss stage (and Dark Star) has none and shows the plain box.
  Being part of the HUD's picture, the tracker shows and hides with the
  HUD (cutscenes, the goal room, boss intros), in widescreen and beside
  co-op's split HUD alike.
- Boss Battles Extended (`src/boss_battles.cpp`, default off). Include Waddle Doo,
  Include Adeleine, Include King Dedede (on): Waddle Doo (1-1), Adeleine (1-2)
  and the possessed King Dedede (1-3), whose fights are rooms of their own in
  the story, come first in Boss Battles' list (`D_800BE438`), and the crystal
  shard each leaves ends its fight as the bosses' crystals do there. Random
  Order (off): the whole list is shuffled for every run.
- Back to Main Menu (`around_planet_input`, default off): B on the planet select
  goes back to the file select, as B on the stage select goes back to the
  planets. The game's loop has the way back (`D_800D6B78` after
  `func_80159A54_ovl4`), but no button there took it.
- Co-op (`coop`, default false). **Experimental: a large and still buggy
  feature set** -- the game was made for one Kirby, and what follows is
  how each part of it was taught about up to four, with what was and
  wasn't verified. In a level, START on
  controller 2 drops in a second Kirby, drawn as Keeby (yellow), with full
  health. A player who leaves comes back with the health it left with. A Kirby going down while others play on costs a
  life (Deaths Use Lives, on); with none to spare it comes back with half
  the health, as does one joining with START with none left;
  holding START
  for two seconds drops out. Controllers 3 and 4 drop in a third and a
  fourth Kirby the same way, green and blue, each in an object slot of its own (0x6F, 0x6E, 0x6D) with
  its own copy of the player globals; everything below holds for each partner (the camera leans
  toward the partners' middle, a boss's health grows with each player, only
  all down costs a life, the lead going down hands slot 0 to a Kirby
  playing on, any Kirby can inhale any other (a partner holds one in its
  own place), friendly fire is between any two, an enemy picks among all
  the Kirbys playing, and in cutscenes each partner has its place and
  colour), and with three or four players the HUD's health row and
  ability box are split in quadrants (players 1 and 2 left, 3 and 4 right:
  six pips at half size each way over the bar's own bands, the empty slots
  the game's shape at half size darkened as the bar's are, and the ability
  combiner at half size tinted in each player's colour). The colours are
  the game's own for its four Kirbys in the minigames (model 0x300B8,
  texture animation 0x300B0 started at the player's colour: how many
  players before them picked the same character in the select): body
  palettes 0x303A3-0x303A9, arm and foot colours, read from the ROM
  through the game's bank tables; a partner's model is a copy with Kirby's
  own palette entries and colours replaced (other skin colours follow the
  nearest), and the HUD tints are its arms' colours. The camera follows a point between the two,
  nearer the lead (30% of the way; `func_800FA5C0`, its focus); with either
  off screen for half a second (by
  the game's own view x projection) the partner flies back to the lead as
  a star, as a helper does in Kirby Super Star Ultra (hidden and held while
  the invincibility candy's sparkles travel to the lead, with a minigame's
  little-star twinkle, sound 0x26C, as it sets off, and the game's
  big faceted five-pointed star (the one Kirby spits after inhaling two
  things, `reqStarShotTrk`, bank 2 model 0x20002) spinning among them in
  that player's colour: only drawn, on an object with no update or move
  (`D_800DD8D0` bits 8 and 4) and no process of its own, from a copy of
  the model whose list lights it (the model is untextured; its colour is
  the lights': an ambient and a light in a solid version of the player's
  colour, and a white glint that whitens a facet or two) and puts the
  game's lights back after it, gone when the partner
  lands. The star always faces the camera and spins in the picture like a
  shuriken (its turns, for the model's kind 28 RPY matrix, worked out each
  frame from `D_800D799C`'s eye), its lights set from the camera's way so
  it is lit alike whichever way the camera looks; one climbing a vine or
  a ladder, action 0xD, lets go there and falls, or its climb would pull
  it back onto its vine), a pit costs one
  health and brings that Kirby back by the other, and a new room (or the
  level again after a lost life) brings the partner along with the health
  and ability it had. A Kirby that runs out of health while the other
  plays on goes through the game's own death (its animation and cry, the
  death music a little quieter, the dark flash fading out over a third of
  a second, the camera gliding over to the one left) without what would end the level (the
  world held, the screen dark, the level's end; `coop_around_death` and
  the wraps after it), then goes in the game's usual enemy death puff
  (`func_800FD754` kind 0); START brings it back. The death music
  interrupts the level's song without restarting it: it plays on a second
  sequence player made in the synthesizer's unused slot while the level's
  (whatever it plays, a boss's too) is held, its clock, voices and volume
  changes all standing, and when the death music ends the song carries on
  from the sample it stopped at; a song change the game asks for meanwhile
  (a new room's, the game's own death when all are down) wins (coop.cpp,
  "music"). If it was player 1's Kirby, player 2's takes its place as the
  game's player, controllers swapped, until player A comes back (then A
  leads again) or the level ends. Only both going down costs a life (the
  game's own death, whole); the room then starts again with player 1's
  Kirby leading and the others who played in the level back beside it,
  and the last Kirby's death animation plays (the game's world hold,
  `func_8011DA34`, reaches processes through stale per-slot pointers, and
  a partner made mid-level may own that memory: `func_800B1E08` leaves a
  Kirby's process alone unless the slot is its own). A game thread ended
  while it waits inside a partner's turn (the object manager waits there
  for the partner's thread process; halberd_run_hook then jumps to the
  thread's start without unwinding) trades slot 0 and the partner back
  first (`coop_thread_ended`). A new partner starts
  on the lead's spot, not at the height `plyInit` gives it (its piece of
  path's end, the top of 2-1's rising-sand room). Where a helper carries
  Kirby only the lead is carried (a partner starting there is plain Kirby;
  before, each made its own ride and stood invisible and frozen, or ran
  beside the track) and every partner rides along, held there (no falls or
  hits) and drawn with the game's own riding pose, in its colours: on King
  Dedede (2-2's sixth area, 4-4's and 5-4's third: the area's kind 8,
  `func_800F8560`) stacked on the carried Kirby's head, each 8 units
  behind the one below so the stack leans back (the lead's model again
  with only the carried Kirby's parts, Dedede's drawn out of sight so the
  feet keep their colour); in Waddle Dee's minecart, sled and log raft
  (4-2's second area, 5-1's third, 3-2's fourth: kinds 6, 5, 4) the same
  way, stacked on the head of the Kirby in the one vehicle (that Kirby
  drawn again in its pose for each). While the lead gets on (Kirby's own
  moves 0x4B-0x4E, which are no scene for the partners) the partners stay
  where they are, in play and seen, with no flight back meanwhile; once it
  sits each flies from there to its seat as a star (as one flies back to the
  lead), and those standing where Dedede will stop (2-2) make room for him
  first (`spot_make_room`)
  and rides from when it lands, as does one joining on the way; the stack
  is in the order they sat, and those above one that gets off ease down
  into its place. The helper's own Kirby (hopping in, riding) is drawn in
  the lead's colours, and the helper stays the lead's when players trade
  places (before, a partner could get on alone and a player 2-4 lead hopped
  in as pink Kirby); a lead riding a partner's head when a raft or sled
  claims it is first put at the partner's feet (it hung in the air, a
  softlock). Whoever walks up to a raft, sled or helper gets on it
  first, in their own colour (of a stack, the one on the ground), and
  leads from then on (`boards_another`; the game only looks at slot 0). At the end of
  4-4's and 5-4's ride King Dedede throws every Kirby aboard, one after
  another (`draw_thrown`). A partner coming into a room under a door
  that closes behind them goes to the lead instead of being crushed. In piggyback riders turn with their carrier, but an ability's
  side pose or aim turns only the Kirby using it (but the laser sword, Spark + Cutter,
  which stays out: its rider turns with the carrier unless they steer), and an
  ability ending with the stick still held stands on the head instead of
  walking off. A Kirby whose model changes on a head (sitting down,
  an ability) is drawn that frame without RT64's in-between frames, as are
  the Kirbys drawn after it (they were matched to the wrong matrices: a
  flash at 60 fps). Everyone aboard steers
  (buttons ORed, the d-pad and stick of whoever pushes furthest, the lead
  first on a tie); a swap of places trades only who plays which; a hit
  costs everyone aboard one health (`change_kirby_hp`), one left with none
  goes down and the ride goes on (the lead's place first going to the
  healthiest rider), and the lead's pit, or a hit nobody has health
  for, is everyone's death; a new room (the ride's end) brings
  everyone along as any does, and a ride over without one flies each back
  to the lead. When a helper in a level takes Kirby through
  a scripted move (helper.c: onto Dedede's launch platform in 3-3's fourth
  area and the like) the partners fly onto the lead's head and ride along,
  and a lead that rode on a partner's head is put down first (it hung
  there, scripted, and the move never started). A Kirby that goes into a
  door walks in alone (the others stay where they are, no flight back meanwhile) and
  everyone comes out of the new room's door with it. A partner that goes into a door leads
  through it (its door state is in its copy of the player globals). Each frame a
  Kirby is on a piece of path ending in a door, that door's room goes to
  the next-room globals (`func_800F9438`); player 2's is put back unless
  player 2 goes in, else its door won (1-3's shafts led back to the
  castle wall). For five
  seconds after one player eats, touching the other gives them as much
  health, with a kiss as in Kirby Super Star: both stand still and face
  each other and rise onto their toes with rounded lips (the rising part
  of the game's own jump, animation 0x2009F and its face 0x200A0, from the
  jump action `func_8016DDE8_ovl3`, its last pose held; they stay on the
  ground) while the mouthful's pop and Bumper Crop Bump's fruit chirp
  (sounds 0xE5 and 0xF1) play together, and after 0.7 s the health moves
  with its sparkle and both are idle again. One in the air or busy is
  waited for while they touch; something in a mouth (or one inside the
  other) shares at once, as before. With piggyback, whoever eats shares at
  once with those in its stack, and a kiss is between the two at the feet
  of their stacks (riders held on the heads), every Kirby of the stack
  kissed gaining. A partner's health pips fill one at a time with the
  HUD's health sound, on the game's own health tick (`func_800BD6E0`) as
  the lead's do. The invincibility candy shares too: those kissed (or in
  the eater's stack) become invincible for as long as the eater has left,
  with their own sparkles (the candy's state in `gKirbyState`, as
  `func_80121D3C` sets it; the music is already the candy's). A Kirby coming down onto the head of another standing still
  rides it, as in Kirby's Return to Dream Land: to the game it stands on
  the ground there (its collision commit, `func_801529C0_ovl3`, is
  followed by putting it at the carrier's place on the path, on top of
  the carrier's body as its model is posed, puffed up in the float
  included), so the game's own landing, standing and fidgets play, it
  moves and faces with the carrier, its stick does nothing, B inhales or
  uses its ability up there (up and down with B held, and while its
  ability runs all of its stick: it turns and aims as it likes) and A
  jumps off. From the moment it lands there (and again as soon as B's
  move is over) it sits as Kirby does on King
  Dedede's back (that ride's model 0x20069 and its animation 0x2037E,
  only Kirby's part of it drawn), and each rider is drawn a little behind
  the Kirby under it, so a stack of up to four leans back; a Kirby lands
  on the top of a stack where that top is drawn, and one carrying others
  lands there with them (two stacks become one; a Kirby hurt in a stack
  lets go of all above it). A rider's seat eases to
  the top of the Kirby under it as that one crouches, lands, puffs up or
  has something in its mouth. The carrier
  inhales, spits, swallows and uses any ability with them on top, and its
  float tires sooner for each (1/2, 1/3, 1/4 of the time; not with
  infinite flight); a Kirby with something in its mouth (an enemy, a star,
  another Kirby) can be landed on and carries as well; nobody can inhale a
  rider. A rider falls off when it
  is hurt, or when the carrier is hurt, caught, goes down or swims.
  Through a door or a scene the stack stays as it is: the rider goes in
  on the carrier's head (held as the scene holds a partner) and sits on
  it from the first frame of the next room as the carrier comes out (its
  own walk out there is skipped). A Kirby inhaling with the other in front of it (100 units)
  catches it as it would an enemy: it is pulled in and held, its
  controller with it (a caught lead is made the partner first), and the
  game's own star for no power (`func_801BBFE4_ovl7`) stands in for it in
  the mouth, so B spits it as a star that hurts what it hits (it comes out
  where the star ends, one health less if it hit an enemy) and down
  swallows it: it loses one health (the holder gains it, the gulp's
  `gKirbyState.unk84`) and comes back out by the holder, hurt and knocked
  away as by an enemy; at its last health, or with friendly fire on, the
  holder gains all its health and it goes down. The one caught plays the game's heavy-hit animations
  (`func_80174C10_ovl3`): knocked up while pulled in, tumbling over in the
  star's place while it flies (the star is not drawn), then it falls and
  lands. Held up over the holder's head (C, L or R with it in the mouth,
  `func_80174504_ovl3`) it shows there struggling, in the knocked-up pose,
  sitting on the holder's raised arms (walking and jumping with it);
  down puts it back in the mouth (its power kept for a swallow), B throws
  it as a spit. The star standing in for it (drawn as the game's star
  block) is never shown: hidden as it is made, and kept hidden whatever
  its own processes ask (`func_800AFBB4`, which shows or hides an object,
  is wrapped), so no frame has it; one still about when it comes out goes
  quietly (`func_801AC33C_ovl7`). Only an enemy hit hurts it (the star's hit word: a wall writes 1,
  `func_80199A38_ovl7`). With nothing in its way the star flies its full
  60 frames, out of the picture (the camera stays with the lead): the one
  inside rides it all the way, comes out where it ends, on the path, and
  flies back to the lead from there. Any Kirby that has inhaled before can be caught
  (the inhale counts the catch tested are only kept during an inhale), and
  START held by a new lead (player 1 coming back) does not pause the game.
  A Kirby going into a door with another in its mouth goes in with its
  mouth empty and lets the other out by it (what is in the mouth is kept
  between rooms and made again by the next room's `func_8011CCB8`), and a
  partner is made with an empty mouth, not with a copy of the lead's.
  A Kirby caught with a copy ability brings it along for a swallow: the
  power is recorded as an inhaled enemy's (`firstInhale`), so swallowing
  gives the holder that exact power, single or combined, through the
  game's own swallow (`func_8011E190`: the ability, its sound and the HUD
  panel) and the one swallowed loses it. Spat, it keeps its power: the
  star is the plain one for no power, as before, and the recorded power
  is taken back.
  In the goal room's game each player dives; the first to land
  waits for the other before the prizes go, and the level ends once.
  A prize one Kirby lands on is its own: no other lands on it or sends it
  away with the rest, and each holds its own up (a partner's runs as the
  partner's). The game gives a prize's sparkle back when it is landed on
  and again when it is sent away; with two players that freed a particle
  twice and the game hung for good as the screen went black, so the
  sparkle is given back once, at the landing (`func_801F0EC8_ovl10`).
  Each Kirby has its own spot there: they walk in and aim in a row across
  the blanket's corner, 46 units apart (every other one a step back, so
  that neighbours stand clear in the top view), and one that lands where
  the camera would show it on another steps aside before its prize is
  held up (`coop_around_sleep`). In that room a joining partner is not put
  on the lead's spot (the game walks it in) nor brought back from off
  screen (the room has its own camera); with four Kirbys the game's
  animation pool (AObjs, sized for one Kirby) ran out and the game stopped
  on its fault screen, so each of the game's object pools (AObjs, model
  parts, materials, matrices, processes, threads) gets more from RAM above
  the game's 8 MB when it is empty (`coop_around_pool_pop`; a game
  `fatal_printf` now shows in the log), and a frame's drawing memory is
  larger while partners play (`gtlResetHeap`).
  The last boss's fight (7-1, `ovl17`) has its own flying controls and its
  own death: Kirby's start there makes the boss, so only the lead's does
  (`func_801E0A74_ovl17`; there was a boss for every player); partners
  fly out from behind the lead at the start and when they come back; the
  camera is behind the middle of everyone, and backs off and widens its
  picture until all are in it (`func_801DC98C_ovl17`; past 1500 units the
  rings around the place would come between); one going down leaves the others
  playing (`func_801DC460_ovl17` runs as any death); and each player's
  Ribbon has her bow and dress in that player's colour (`colour_ribbon`),
  player 1's in red.
  Taking a boss's crystal, both hold it up and dance, side by side
  (`func_8011E438`, run again for the other at the lead's place; the
  crystal runs as player 2's once player 2 touches it, so then the lead
  follows a frame later).
  A power star any player lets go of (held up with C, thrown with B,
  knocked loose by a hit) acts as player 1's does: it bounces about,
  any player can inhale it, and any player's thrown star combines with a
  star or an enemy's power; a thrown star that reaches another Kirby
  bursts there and gives it its power, or the two combined by the game's
  own table (`func_8011E1E8`), shown in that player's part of the ability
  box. A thrown or spat thing with a power (a star, or an enemy with a
  copy ability spat out) that meets a star another Kirby holds up (or
  that Kirby) combines with it, and the holder keeps holding the combined
  star up: made as C makes one (`func_80174504_ovl3`: `func_801BC27C_ovl7`
  held by the mouth's process, `func_801A9618_ovl7`) in place of the old
  one, in the held star's update (`func_801A9930_ovl7`). Two such things
  from two Kirbys that meet in flight make the combined star where they
  met, on the loose (`reqMixStarTrk`, as `func_801A0244_ovl7` makes one).
  Powers combine by the game's table, `func_8011E1E8`: the same power
  twice makes its double, and a combined power keeps itself (as
  swallowing a combined star with an enemy does); a thing with no power
  combines with nothing. (A partner's held star used to burst at once: the joint it sits on
  is picked by comparing the holder's model, `func_800AA8E4`, and a
  partner's is a copy, so those checks are asked of the copy's source.)
  `coop_boss_scale` (default 100, "Boss health" in the menu, 0-200%
  in steps of 25 in the menu): a boss (and a miniboss: anything that puts up
  the boss bar) starts with its health plus that percent of it for each
  player after the first while a partner plays (`func_800BC1FC`, the boss
  bar's start, and the health it was read from; Whispy Woods keeps its
  own, `D_800D70D8`; Miracle Matter's seven elements each have a count of
  hits besides, which grows with it: `scale_elements`); a player joining during the fight adds its share
  then (the boss's health and the bar's, the bar kept as full as it was),
  while one leaving or going down takes nothing away and coming back adds
  nothing again. `coop_friendly_fire` (default false, "Friendly
  fire"): a Kirby's copy-ability shots and effects hurt the other Kirby as
  an enemy's touch would (the game's own `func_8010FC30` test and
  `func_801105E8` hurt, once a frame); not the inhale, the air puff, the
  jump's hit or a spat star (an enemy spat out). A Kirby spat or thrown
  by another, riding its star, hurts any other Kirby it flies into (one
  health, the game's own hurt, as a Kirby an enemy threw does), not the
  one that spat it, and flies on. Partners in cutscenes (always with co-op, for every player in
  the game or with a controller in use; older files' `coop_cutscenes` is
  ignored): in Kirby's scripted moves in a level (his actions 0x46 to
  0x55, `plydemo.c`: a door, the warp star) the partner is hidden and
  Kirby is drawn once more beside himself as the partner, behind him and
  to his left in the picture, in the partner's colours (its matrices made
  anew for the second draw, as a second draw in a frame would otherwise
  share them); a partner put on the lead's spot (joining, a room's start, a
  boss's arena, a flight back) steps out of it by itself, ahead of the lead
  along the path (behind it is often the door just come through), each
  place to its own spot 50 units further on (the partners no longer bunch
  up at a level's start; one stopped short by a wall or a ledge next to
  another Kirby takes a spot behind the lead instead), as if its
  player pushed the stick for a moment, stopping at a ledge (one put there
  in the air, as when the lead rises out of 2-1's sand hole, lands first;
  under water it does not step, as a swimming Kirby would swim on),
  and the story cutscenes (ovl6,
  Kirby's own models there: bank 4's 2-5 and 0x58) show Keeby beside
  Kirby once player 2 has played and not dropped out. On the title screen
  a Kirby for each further controller port the game counts
  (`gValidControllerCount`; one plugged in there is counted at once) stands
  beside the game's own in that player's colours: his model, animation
  (each a few frames behind the one before) and draw again (`func_800AB2C0`),
  in the gaps of the cast (player 2 at his left, 3 beyond Adeleine, 4 past
  Ribbon); the file select and the planet select have no Kirby. The
  stage select has him once a stage is picked (the camera pulls back from
  the sketchbook to the cast around it: model 0x300B8, the minigames'
  Kirby, waving): the players who will start the stage stand at his left
  and behind him, each a few frames behind the one before. (In
  widescreen the backdrop's lists were written over the first copies of
  the partners' models, so player 2's Kirby there broke into huge yellow
  and orange polygons; they now have RDRAM of their own.) With co-op on
  a level starts in co-op: when the game starts playing one
  (`func_800F6AD4(0)`: a stage picked, the next, the room again after a
  lost life; not a door to the next area) everyone on a port the game
  counts, with a controller there now (the count never goes down), who is not in
  joins at once, as with START, but free; a
  player who dropped out (holding START) stays out, level after level,
  until START again. Those players are also beside Kirby in the story
  cutscenes and the Theater's movies (`func_80154D60_ovl6`, states 21 and
  34) without having played. Leaving a level (not for its next area)
  with player 2-4 leading gives player 1 the lead (the menus' controller)
  back, and each player keeps their own power and health: player 1
  playing as a partner trades the player globals with the leader, and a
  player down then starts afresh; the powers (and healths, up to a
  joiner's 3) of those who join at the next level's start are their own
  from the last level's end (none after a game from the file select,
  `func_800A2CE4`). A combined power star meeting a plain one (or a
  Kirby's power) swaps a power with it: one of its pair, at random, makes
  way for the other, and the power left over is a star on the loose; two
  combined ones swap one each. Food taken on a helper's ride (King
  Dedede, Waddle Dee's vehicles) heals everyone aboard at once, by what the
  food is worth, also when the one who ate had full health. START on a port in a level that brings no one in says why in the
  log (the port not connected for the game, just left, no free place).
  A partner made on the lead's spot (a level's start, a new room, a join)
  no longer walks out of the lead: it is put at once beside it along the
  path (`func_800F98EC`, `func_800F9020`; picture left or right, the
  side a scene draws it on), so it is there from the first frame; after a
  new room's walk out of its door it eases from where its copy was drawn.
  In 4-5's lava each takes a stepping stone of its own. The goal game's
  camera (the prize wheel's process) waits until every Kirby has landed,
  not only the lead (`D_800E9C60[0]`). In the goal room each Kirby walks
  in on its own lane from the start (no sideways slide). A room entered by
  a ladder (MapIn with `gKirbyState.unkB` 5) draws the partners on the
  ladder behind the lead's climb, and they stay on it. A Kirby that flew
  back stays with the one it flew to (the ground there may move, 5-3's
  lift); a walk out of the lead, where one is still needed, stops after
  1.5 s, its own distance, or when the lead's player moves.
  The arenas of 1-4 and 2-5 are rings (one closed piece of path, the camera
  outside it looking in), where a lean toward the others brought the camera
  in: there it goes around the ring to the players' middle (`ring_frame`) and backs
  off, then widens its picture, until everyone is in it (`ring_fit`).
  Nobody flies back there for being far apart or out of the picture.
  Whispy Woods' first half is his three small trees' health, so there a health
  scale makes the trees tougher (`scale_whispy`; before, only the bar grew).
  Boss Battles (state 33) is co-op too: each boss is a level's run of its own
  (`func_800F6AD4(1)`), and everyone comes along to the next with the health
  they have. As in the game's own mode there is one life each: a player who
  goes down stays out until the run ends, the others fight on, and with
  everyone down it is lost. The results ("It's hopeless...", "Congratulations!",
  "Perfect!") show every player's Kirby (`coop_around_battle_results`), and a run is
  perfect only if everyone ends it with full health (the game looks at the leader's).
  The partner flies back
  when far apart (450 units) as well as off screen, and the camera never
  leans more than 120 units from the lead. The lean eases once per camera
  tick, so it waits while the game holds the camera (paused, the lead's
  last fall); where the lead crosses into a path node with a camera of its
  own (1-2's start walking back left stands still) or another Kirby takes
  the lead, the jump the lean makes there is eased out
  (`func_800FA92C`) instead of snapping. In a boss fight (the boss bar
  up, the boss standing) the camera is at the plain midpoint and a partner
  flies back only after two seconds out of the picture with the lead in it
  (Acro's arena moves on and leaves a Kirby behind; Whispy Woods' shows it
  all), not for being far apart, and does not step out again. In a boss's
  room a spat Kirby whose star leaves the picture flies back from there
  (`boss_room`): past 5-5's arena there is no floor. Palettes of up to 32 colours are recoloured (only colours with as
  much blue as green, Kirby's pink, are made the player's), which takes in
  the needle form's spikes (a 32-colour palette, its first 16 Kirby's
  pink), so they are in the player's colour: the stone
  form's rock loads 64 (as the ice form does) and keeps its own grey (a
  16-colour copy drew it black). The recoloured palettes are kept by
  source, colours and player in 128 slots (a cutscene's Kirby models hold
  up to six skin palettes each, their faces, so three players took more
  than the 24 there were, and the last one made took the first slot, which
  player 2's body was drawn from: player 2 came out white); when fewer
  than 16 are free, every palette and model copy is made again, and none
  in use is ever given to another. The game's own HUD is split while they
  play: the health row holds both players' pips at half height, player 1's
  pink and player 2's yellow (the HUD theme's pictures, recoloured; empty
  slots the game's slot shape at half height, darkened line by line as the
  bar's own are, so its bands line up), and
  the ability box is split into rows the same way (player 1's power on
  top, player 2's below, half size; the whole box, frame included, pink
  above and yellow below); the point-star / boss row and the
  lives stay as they are. In each of the five HUD themes (the file
  select's display setting) the split follows the theme's own pictures:
  the bar's pattern stays where it is, an empty slot that is a mark (an
  X, a ring, a frame) is drawn smaller as it is, and only the theme's
  panels are tinted (the dark LCD theme's by their lines). `src/coop.cpp`: the
  second Kirby is the game's own player object (job 0x12) in object slot
  0x6F, and whenever the object manager runs it (`omGUpdateObj`,
  `omGDispatchProc`) it impersonates player 1 -- slot 0 and 0x6F trade
  places in all 143 per-object arrays (`coop_arrays.inc`, from the decomp's
  map), the player globals trade places with player 2's copy, the player
  controller reads controller 2 -- and everything is traded back
  afterwards, since the player code means "the player" by globals and slot
  0. What player 2 makes in its turn (the inhale, its shots) and the
  enemies it catches run the same way, and its hit list entries are its
  own, so player 2 inhales, swallows and spits on its own. Enemy hits on
  player 2's body (`func_801105E8`) and its knock-out (`func_8011D40C`) are
  run in player 2's place too. Kirby's light (with the hurt blink) is a
  global the draw reads, so each Kirby is drawn with its own, and the
  partner is drawn 6 units to Kirby's left (away from the camera) so
  where the two overlap they clip instead of flickering; Keeby is
  player 2's model drawn from a copy whose skin palette and arm colour are
  made yellow (the game's own palette, recoloured at run time; skin
  coloured primitive and environment colours too). The goal room's Kirby
  (its own draw, `func_801F2964_ovl10`) sets its palettes per frame from
  the original model, so what a Keeby draw emits is recoloured as well. Tested in
  level 1-1: joining, walking, jumping, enemy hits, inhaling and swallowing
  an enemy, dropping out and back in, catching up, coming back after a lost
  life. Each enemy goes for one Kirby, chosen at random among those
  playing when it first runs (a boss or miniboss chooses again every 8 to
  14 seconds of its fight; what an enemy shoots, and a boss's parts, go
  for whom it goes for): an enemy going for player 2 runs as player 2
  does, slot 0 and 0x6F traded for its calls, except for its checks
  against the players' hit lists (`func_80110150`, `func_80110B00`,
  `func_80110FD4`), which run untraded; after a hit (a catch, a blow) the
  rest of that call is the game's own. An enemy catching a Kirby
  (`func_80169430_ovl3`: 1-1's Waddle Doo sitting on, lifting and throwing
  or swallowing him, and the other enemies' and bosses' grabs) resets the
  caught Kirby's own action and ability (its player globals put in place
  for the call: a partner caught mid Fire dash by an enemy going for the
  lead was left dashing, and the lead reset), and goes for the one it holds
  until it lets go; a caught partner does not fly back. A Kirby left hidden
  for no co-op reason is shown again and, if still caught, let go by the
  game's own `func_8016BD24_ovl3`: a partner after a second, a caught one
  once the enemy holding it has gone or left its hold, else after five
  seconds (`HALBERD_COOP_TEST_HIDE=<frame>` hides player 2 to try it). A
  Kirby an enemy throws or spits out hurts the other Kirbys it flies into,
  one health as an enemy's touch would (`func_801105E8`), and flies on.
  Kirbys an enemy holds together (5-1's and 5-2's blue drops in the pits,
  bank 0 entity 0x23, `func_801EABC0_ovl9`, which swallow Kirby and throw
  him up: catch 6, `func_80169C10_ovl3`) come out one after another, 8
  frames apart, not as one; and a Kirby flying back to a caught one lands
  where that one last stood instead (`HALBERD_COOP_TEST_CATCH_ALL=1`,
  `HALBERD_COOP_TEST_RETURN_CAUGHT=1` to try them).
  The level's moving collision pieces (a room's bank 5 entities,
  `ovl2_10.c`: 3-3's logs that sink while stood on and float back up,
  falling and tipping platforms) ask `func_8011E244` which piece Kirby
  stands on; asked by a piece, it answers for any Kirby playing, not
  player 1 alone. Tested in 1-1 (its first enemy,
  going for player 2, turns back past player 1 to it; either player
  inhales it) and 1-4 (Whispy Woods turns to the one it chose). Helpers
  are untested with two players, and of the bosses only Whispy Woods
  (both halves knocked out
  with the test aid below, the crystal pose for two). `HALBERD_CHECK_LISTS=1` checks the game's particle lists around every hook and names the one that broke them. `HALBERD_COOP_TRACE=1` logs player 2 once a second and the
  lead's actions; `HALBERD_COOP_TEST_BOSS_KO=<frames>` knocks a boss out
  that long after its bar starts (Whispy Woods, or a boss taking damage
  through `D_800EC660`); `HALBERD_COOP_TEST_TARGET=1` (or `2`) sends every
  enemy to the lead (or to player 2);
  `HALBERD_COOP_TEST_POWER=<lead>,<partner>[,...]` gives
  powers after a join, `HALBERD_COOP_TEST_DROP=<frame>[,<lead's frame>]`
  knocks one loose, `HALBERD_COOP_TEST_LEAD=<frame>[:<health>:<the old lead's>]`
  makes the first partner the lead then (once), and `HALBERD_COOP_TEST_P2="<frame>:<buttons>[:<held>[:<stick x>]],..."`
  presses controller 2 that many frames into a level (`HALBERD_COOP_TEST_P3`,
  `_P4`: controllers 3 and 4).
  A partner on no piece of the room's path (its node not one of the
  room's track nodes, which `func_800F9438` reads unchecked) is put back on
  the lead's before it runs, and a Kirby's node is copied to another (the
  lead's, a carrier's for its rider) only once it has one in the room (one
  just made for a new room has -1 until its start runs);
  `HALBERD_COOP_TEST_RAIL=<frame>:<place>` puts a partner off the path to
  try it.

### Cheats

A cheat is a `.toml` file in the data directory's `cheats` (the menu's
Cheats page writes one from pasted codes, and has a button that opens the
folder), listed there under its `name`, off until switched on:

```toml
name = "Infinite health"
author = "you"   # optional
codes = """
810D6E50 40C0    # gKirbyHp (f32) = 6.0
"""
```

`codes` are GameShark codes for the US 1.0 game, one per line, anything
after them or after `#` a comment: `80aaaaaa 00vv` / `A0` / `F0` write a
byte, `81aaaaaa vvvv` / `A1` / `F1` a halfword; `D0` / `D1` run the next
write only if the byte / halfword there is `vv`, `D2` / `D3` only if it is
not (several in a row: all of them); `5000nnss vvvv` repeats the next write
`nn` times, the address advancing `ss` and the value `vvvv`; `DE` and the
other cartridge setup codes are left out. A value with `?`s is picked in the
menu. Button conditions (`D0098AB4`, `D0098AB5`) read the controllers.

A file can also hold several cheats, each with its own switch, listed in the
menu under a heading that opens (`recomp/cheats/crystals.toml`). Each one's
key in `[cheats]` is `<file name>-<its name>`, as `crystals-pop-star-1`:

```toml
group = "Crystals"

[[cheats]]
name = "Pop Star 1"
codes = """
800D6BC8 0007
"""
```

A write to game data is done every VI while the cheat is on, as a GameShark
does. A write into the game's code changes the instruction the live
recompiler compiles, so it takes effect at the next start. The game loads
its parts over one another, so an address can be code in one and data in
another (the minigames' variables): the write is then made to the data;
`code = true` in the file means the code. If the game's code does not
compile with a cheat, the cheat is switched off and the game starts. Before
a cheat that changes the save is first used, the save is kept as
`saves/<name>.bin.before-cheats`. HALBERD comes with a few (`recomp/cheats`,
addresses from the decomp); Infinite Flight is a hook instead of a code. `src/cheats.cpp`.

Texture filters RT64 lacks (`texture_filter = "nearest"`, a different
filter for 2D images): RT64 filters each draw as the game's othermode says,
so `src/texture_filter.cpp` walks each task's display list before RT64
reads it (like `fix_bg_copy`), sets the texture-filter field of the
othermode commands feeding 3D draws (triangles) or 2D draws (texture
rectangles, S2DEX objects) to point sampling as chosen, and puts the words
back once RT64 has read the list (synchronously, in `send_dl`).

### In-game menu

Escape or a controller's Back button opens a settings menu over the game
(`src/menu.cpp`), in the game's colours; the same key closes it, as do B (C
on the keyboard) and "Resume"; with a drop-down list open, Escape / Back
close just the list. Pages: **Display** (screen: fullscreen, window size,
aspect ratio, black border, FPS counter; quality: resolution, supersampling,
MSAA, frame rate, vsync; textures: smoothing, distant-texture detail,
Texture Filter, 2D upscaling; picture: Screen Filter, screen scaling; the
Filters Folder and Clear Filter Cache buttons; advanced: buffering, colour
precision and, on Windows, graphics API, marked "restart", and path tracing,
below), **Mods**, **Cheats** (above), **Controls** (stick, deadzone, rumble,
keyboard player, re-paired at once; the stick working the D-pad; the Buttons
table, below), **General** (volume, version, Portable Mode, data folder,
licences, reset). Portable Mode makes or removes `portable.txt` as HALBERD
closes and copies the data folder's files along (`src/portable.cpp`). At the bottom: Resume on the
left; Restart (lit when a change waits for it; HALBERD quits as usual and
starts itself again with the same command line, `src/restart.cpp`) and
Quit together on the right. Resolution, widescreen shape, frame rate and window size are lists of
common values ("Match the window" / "Match the display" among them); a
value set in settings.toml that is not on a list shows as itself. Every
other change takes effect while the game runs: RT64 options are applied on
the graphics thread the way a configuration update is, volume and
controller options at once. When the menu closes, the settings that
changed are written to `settings.toml` -- only those lines, so comments and
everything else in the file stay.

Remapping: the Controls page's Buttons table lists each N64 control (A
(jump), B (inhale), Z, Start, L, R, D-pad, C and stick directions) with its
keys and controller inputs. Choose a cell (click, or Enter / A) and press a
key, or a controller button, trigger or stick direction: it replaces the
cell's binding and leaves any other row of that column it was on (the
footer says which). Esc or Back cancels, Backspace clears (right-click or Y
on a cell clears it too); "Reset to defaults" restores the table. Changes
apply at once and are saved to `[keyboard]` / `[controller]` when the menu
closes; the press that answers a cell reaches neither the menu nor the
game, and Esc and the other hotkeys without a modifier cannot be bound.

Mouse, keyboard (arrows, Enter or the game's A key to choose, its B key
back, its L / R keys switch pages: X, C, A, S unless rebound) and
controller (D-pad or stick, A, B, L / R) all work. While the menu is
open the game keeps running but sees no keyboard or controller input, so
pause the game first (START) if Kirby is in danger, or turn on Menu Pauses
Game on the General page (`[window] menu_pauses_game`): the game, its sound
too, then waits while the menu is open, but for a few frames after each
change, so that it shows.

How it is drawn: RT64 calls a host draw hook (`RT64::SetRenderHooks`) on
its present thread after the game's image, and `src/menu_render.cpp`
renders the menu there with Dear ImGui and its Vulkan / Direct3D 12 / Metal
backends -- the ones RT64 already builds for its developer inspector, set
up the same way. Nothing new is linked and RT64 is not changed. The menu
only updates while the game presents frames. Checked on Linux with Vulkan
(lavapipe): drawing, mouse, keyboard and a virtual controller
(`HALBERD_TEST_PADS`), changes applied live and saved, the game seeing no
input while it is open. The Direct3D 12 and Metal paths are built in CI
but have not drawn a menu yet (CI has no GPU that runs the game), and the
path-tracing switch needs a ray-tracing GPU. `HALBERD_TEST_MENU=1` opens
the menu at start (for tests).

### Keys and hotkeys

Defaults (same as the native port): Return = START, X / C / Z = A / B / Z,
arrows = D-pad (**this moves Kirby**), WASD = stick, I J K L = C up / left /
down / right, A / S = L / R. Keys are physical positions named after the US
layout. Remap on the menu's Controls page or in `[keyboard]`.

Escape (or a controller's Back / Select / View button) opens the in-game
menu (below). F11 or Alt+Enter toggles fullscreen, Ctrl+Q quits (as does
closing the window). A hotkey without a modifier on a key that a game control uses is
disabled with a warning (the game keeps the key); while a hotkey with a
modifier is held, the game does not see its key, so Alt+Enter never presses
START.

### Controllers

Any controller SDL knows as a game controller works (Xbox, PlayStation,
Switch Pro and most others; more mappings can go in `gamecontrollerdb.txt`
in the data directory). Defaults: A = A, X = B, Start, LB/RB = L/R, either
trigger = Z, D-pad, left stick; right stick and Y / B = C buttons. Remap on
the menu's Controls page or in `[controller]`.

Controllers play on N64 ports 1-4: each takes the lowest free port the
keyboard does not play on when it connects (hotplug) and keeps it until
unplugged. The keyboard plays on port 1, so the first controller is player
2; set the keyboard to another player or off (`keyboard_port`, or Controls
in the menu) to have a controller play as player 1.

Kirby 64 counts its controllers once, at boot, as on the console
(`osContInit` in `src/main/contpad.c`: `gValidControllerCount`), and the
mini-game menu offers that many players. The game sees the keyboard's port
plus every connected controller (`connected_ports = "auto"`, the default;
there is no menu row for it): those plugged in when it starts, and one
plugged in later joins the game's count as the next player (input.cpp,
`input_sync_game_ports`, before the game's per-frame player mapping
`func_80003DC0`). A counted port stays connected while its controller is
unplugged, so players never shift. `connected_ports = 1`-`4` in the file
counts at least that many ports from the start; a port holding a
controller always counts too (an older menu row wrote `2`, which kept
players 3-4 out of co-op).

### Scripted input (headless runs)

    KIRBY_INPUT_SCRIPT="<step>,<step>,..."

Steps run in order; presses do not block, so they can overlap (ORed
together and with real input). `src/input_script.cpp` has the full syntax:

| step | meaning |
|---|---|
| `<frame>:<buttons>[:<hold>]` | press at VI `<frame>` since the game started (60/s) |
| `+<n>:<buttons>[:<hold>]` | press `<n>` VIs after the previous step |
| `?<addr>[.b\|.h]<op><value>[~<buttons>[/<period>]][@<timeout>]` | wait until the game RAM value compares true (`== != < <= > >= & !&`), tapping `<buttons>` every `<period>` VIs meanwhile; after `<timeout>` VIs the run ends with **exit code 4** |
| `=<addr>[.b\|.h]=<value>` | write game RAM (a test aid, e.g. health) |
| `%<addr>[.b\|.h]` | print the value (`[halberd] script: peek ...`) |
| `!<label>` | print `[halberd] script: mark <label> at frame N` |

`<buttons>` is `A B Z START L R DUP DDOWN DLEFT DRIGHT CUP CDOWN CLEFT CRIGHT
NONE`, joined with `+`, plus `SR SL SU SD` for full stick deflection and
`QUIT` to end the run (exit 0); `<hold>` defaults to 6 frames. Addresses are
N64 addresses of the game's symbols (`gGameState` is `0x800BE4F0`); the
coverage harness lets scripts name them. A script of `<frame>:` steps only
is the original timeline format (any order). `KIRBY_INPUT_SCRIPT=autostart`
presses START, D-LEFT, A in turn, one a
second, from frame 120: START and A get through logos, title and file
select, and the D-LEFT answers the yes/no prompts (instructions, world 1-1
cutscene) with "no" so they do not loop. It reaches level 1-1 in about 17
seconds and then keeps cycling, so inside the level START opens and A
closes the pause menu ("Continue / Try Again") every three seconds. Example
timelines:

    KIRBY_INPUT_SCRIPT="300:START,420:A,600:DRIGHT:120,900:QUIT" halberd-recomp rom.z64
    # tap START until the file select (game state 10), then A until the planet select (11)
    KIRBY_INPUT_SCRIPT="?0x800BE4F0==10~START/40@5400,?0x800BE4F0==11~A/30@1800,+600:QUIT"

### Test aids and the coverage harness

Off unless asked for; for testing, not play:

- `HALBERD_WARP=<world>-<stage>[@<area>]` (world 1 Pop Star .. 7 Dark Star;
  stage 1-based, the boss being the last: 4/5/5/5/5/4/1 per world): the
  first planet select and planet map after starting a file return at once
  with that choice, so the game loads the stage itself. `@<area>` enters at
  that area the way a door does (`7-1@2` is the final boss).
  `HALBERD_WARP=state:<n>` replaces the first planet select with game state
  `<n>` (18: ending after Miracle Matter, 19: final ending and credits).
  `src/test_aids.cpp` says exactly what is written where; the hooks are
  in `src/game_code.cpp` (`kEntryHooks`, `kWraps`, `kHookFuncs`) and the
  "coverage test aids" block of `kirby64.toml`.
- `recomp/tools/make_save.py OUT.bin [--complete N] [--new N] [--progress N:W:S]`
  writes an EEPROM image (default: file 1 at 100%, as the game's own debug
  completion `saveForceCompleteFile` leaves it), generated from the save
  format in the decomp; put it at `<data-dir>/saves/kirby64.n64.us.1.0.bin`.
- `recomp/tools/coverage/coverage.py list | run <target>... | run --group G | all`
  boots each target (every stage and boss, the menus, minigames, theater
  cutscenes, endings) from a complete save, navigates by waiting on game
  variables, records the window at 2 fps and writes a contact sheet, the
  log and a verdict (ok / crash / hang / exit-hang / nav-timeout) per target,
  using SDL's `disk` audio driver. `recomp/COVERAGE.md` has the results
  and how to reproduce them.

### Test controllers and input log

    HALBERD_TEST_PADS="<frame>:attach,<frame>:detach:<n>,<frame>:<n>:<inputs>[:<hold>],..."

plugs in SDL virtual game controllers (numbered by attach order), unplugs
them, and holds their inputs: SDL controller names joined with `+`
(`a+start`, `lefttrigger`) and stick positions (`leftx=0.6`, `righty=-1`).
Frames count VIs like `KIRBY_INPUT_SCRIPT`; frame-0 entries happen before the
game boots. They go through the same SDL events and mapping layer as real
controllers, so hotplug, port assignment and `[controller]` bindings can be
tested without hardware. `HALBERD_LOG_INPUT=1` prints every change of each
port's N64 buttons and stick, e.g.
`HALBERD_TEST_PADS="0:attach,0:attach,300:2:start"` logs
`controller ports connected for the game: 1 2` and later
`port 2 buttons START`.

### Headless (CI)

`.github/workflows/recomp-host.yml` builds the program (no ROM) on Ubuntu
and runs `recomp/tools/ci-linux.sh`: `--version`, `--check-recompiler`,
`--renderer-test` on lavapipe under Xvfb, the settings file being created and
a broken one being reported, and `cmake --install`. The script runs the same
way locally (`recomp/tools/ci-linux.sh [DEPS_DIR] [BUILD_DIR]`, build tree
`recomp/build-ci` by default). Windows and macOS jobs do the same with
`tools/ci-windows.sh` and `tools/ci-macos.sh` (see "Other platforms").

    Xvfb :99 -screen 0 1280x1024x24 &
    export DISPLAY=:99 SDL_AUDIODRIVER=dummy
    export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json   # Mesa lavapipe
    recomp/build/halberd-recomp --renderer-test=4     # prints the Vulkan device, exits 0
    recomp/build/halberd-recomp --quit-after-frames 600 baserom.us.z64

`[halberd] RT64 ready: API Vulkan, device "llvmpipe (...)"` confirms the
renderer; `import -window root shot.png` (ImageMagick) captures the window.
`HALBERD_STATS=300` adds a line every 300 VIs with the number of graphics
tasks, audio tasks, controller reads and screen updates so far, which tells
apart a stalled game thread (tasks stop, screen updates continue), a stalled
renderer (both stop; on lavapipe this is usually LLVM compiling a new
pipeline) and a healthy run (≈30 graphics tasks and 60 audio tasks a second).

Once quit has been requested (window closed, `--quit-after-frames`, `QUIT`),
a crash while the runtime tears down the game threads is turned into a
direct exit with the requested code, so unattended runs report 0, not
134/139. A crash *before* the quit request is never masked.

## Status (verified headless, Xvfb + lavapipe)

- Without a ROM: configures, builds, `--check-recompiler` passes,
  `--renderer-test` initialises RT64 on `llvmpipe` and presents the
  pre-boot clear.
- With the ROM (game code recompiled live at start, n_aspMain
  interpreted): HAL/Nintendo logos, title, file select (EEPROM save written
  to `saves/kirby64.n64.us.1.0.bin`, 2 KiB), level 1-1 with the HUD; graphics
  ≈30 tasks/s in menus and ≈19/s in level 1-1 on lavapipe (not compared
  against hardware), audio every VI, controller read every VI.
- Playable: a scripted run walks Kirby through the start of 1-1, jumps,
  floats, inhales, and meets Waddle Dees, N-Zs and a Bronto Burt; contact
  damage drains the health bar as on hardware. Checked from a video of the
  Xvfb display (`ffmpeg -f x11grab`), not only from the task counters.
- Application (game runs on Xvfb + lavapipe, keys sent through XTEST,
  controllers simulated with `HALBERD_TEST_PADS`): `settings.toml` is
  written with the defaults on first run; a broken file is reported line by
  line and the defaults are used; non-default settings take effect (a
  1280x720 window; `resolution = "original"` visibly 240-line next to
  `"window"`; `aspect_ratio = "expand"` fills a 16:9 window; RT64 reports
  MSAA 4x and vsync off; `volume = 25` gives 0.247 of the RMS of
  `volume = 100` over the same music, captured with SDL's disk audio
  driver). Remapped keys and controller buttons, the stick dead zone, two
  to five controllers with hotplug and port reassignment, and the count of
  connected ports the game receives all show in `HALBERD_LOG_INPUT` /
  startup logs. F11 and Alt+Enter toggle fullscreen (checked under a
  minimal EWMH window manager: the window becomes 1280x1024 and back) without
  pressing START, Ctrl+Q exits 0. Window title, `WM_CLASS` and the 64x64
  icon read back from the X server. Not verified: physical controllers and
  rumble, a desktop window manager or Wayland, the mini-game menu actually
  offering four players (only the port count handed to `osContInit` was
  checked).
- Rendering compared side by side with mupen64plus (Z64gl LLE video + Z64
  LLE RSP throughout, Glide64mk2 for the level select) on logos, title,
  file select, copy-ability tutorial, the attract-mode and new-file
  storybook cutscenes, the Pop Star level select, the 1-1 intro drawing,
  level 1-1 with the HUD and the pause menu. The storybook border now
  matches (it was noise before `s2dex_bg_copy.cpp`). The differences left
  are, as far as checked, on the reference's side: Z64gl draws dark wedges
  over the level-select sky (Glide64mk2 and HALBERD do not) and the intro's
  space scenes,
  seams across `G_BG_COPY` images (HUD, tutorial text box), and loses the
  cutscene border after its first frames (the game draws it for ~13 frames
  into its three framebuffers and relies on them keeping it). Dark Matter's
  edges are grainy here (RT64's noise dither) and smooth in Z64gl; which
  one matches hardware is not verified. Not compared: the game-over screen.
- Graphics throughput on lavapipe is bound by its rendering: at `resolution = "window"`
  (3x at 960x720) a level-1-1 task takes 40-50 ms in `processDisplayLists`
  (≈19 tasks/s); at `"original"` 22-26 ms (≈28 tasks/s). Screen updates
  cost ≈1 ms on average; up to ~10 of them queue behind slow tasks in the
  level, ~100 during the pipeline compiles at boot.
- Audio, compared with mupen64plus 2.5.9 (rsp-hle, audio-sdl) over the
  intro music and level 1-1 with jumps and inhales: same notes and pitch
  (0 ± 3 cents), same tempo (within 0.2%), same stereo image and level
  (±0.6 dB); jump and inhale sound effects present with the same shape. Over
  5.6 minutes of 1-1 on a real-time sink (PulseAudio null sink) the output
  queue stayed at 52-58 ms median with no drift. On this overloaded 4-core
  machine (load ≈9) the game's audio thread loses about 1.4% of retraces
  (host CPU starvation; it would not on the console), and each loss starves
  the output, so such runs have a short gap every few seconds.
- Not verified: any hardware GPU, and audio on a real sound card.
- lavapipe is slow: the first use of each RT64 pipeline stalls the gfx
  thread for seconds while LLVM compiles it. A hardware Vulkan driver
  compiles pipelines natively and should not stall like this (not tested
  here: this machine has no GPU).
