# halberd-recomp — statically recompiled Kirby 64

`recomp/` builds `halberd-recomp`, a PC build of Kirby 64: The Crystal Shards
(US) made by static recompilation. The game's MIPS code is translated from
**your ROM** to C by N64Recomp, compiled natively, and run on
N64ModernRuntime (libultra reimplemented on the host) with RT64 drawing the
game's display lists. Building needs only the ROM: function names and
boundaries come from a symbol file committed here (`symbols/`). This
directory is the host application plus the slot the generated code drops
into. The older native port (`src/pc`, `tools/pc`, `Makefile.pc`, `port/`)
is separate and unaffected.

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
Zelda64Recomp (GPL-3.0) say so in their header.

## Build and run

    recomp/build.sh /path/to/baserom.us.z64
    recomp/build/halberd-recomp

`build.sh` fetches the pinned dependencies (`deps.sh`), generates the game
code and the audio microcode from the ROM (`tools/generate.py`), and
configures and builds with CMake + Ninja. Host packages (Debian/Ubuntu):
`cmake ninja-build clang lld python3 libsdl2-dev libvulkan-dev libgtk-3-dev
libx11-dev libxrandr-dev`. A Vulkan driver is required (Mesa lavapipe works
for headless testing). Windows and macOS: see "Other platforms" below.

Without a ROM and without game code in `RecompiledFuncs/` the build is
**host only**: it links a stub function table and stops at the game
entrypoint (see below).

### Game code

    recomp/tools/generate.py /path/to/baserom.us.z64

needs the ROM (US, sha1 `6cea2d46...`; `.z64`, `.v64` or `.n64`), Python 3,
CMake and a C++ compiler, and nothing else -- the same on Linux, Windows and
macOS. It checks the ROM, builds the pinned N64Recomp and RSPRecomp once,
runs N64Recomp with `kirby64.toml` (which reads the committed symbol file
`symbols/kirby.us.syms.toml` and the ROM) into `RecompiledFuncs/`, and
RSPRecomp on the audio microcode into `rsp/generated/aspMain.cpp`. Files
whose content did not change are left alone, so rebuilding after a
regeneration recompiles only what changed. `generate.py --check` checks the
committed inputs without a ROM (CI runs it on all three platforms). Output:
6403 function bodies, main + 20 overlays, no unresolved jumps. Nothing
generated may be committed: it all derives from the ROM.

`symbols/` holds names, addresses and sizes only -- no code or data:
`kirby.us.syms.toml` (sections and functions, N64Recomp's input) and
`kirby.us.data.syms.toml` (data symbols, used by the coverage harness to
name game variables). They were exported once from our matching decomp
with `tools/export_symbols.sh`, which only maintainers ever run (it needs a
*built* `kirby64_decomp` checkout, reads it without writing to it, relinks
its objects with `--emit-relocs` into `recomp/gen/`, checks `kirby64.toml`
against that ELF and dumps the symbols with N64Recomp's `--dump-context`).
Code generated from the symbol file has the same function bodies as code
generated from the ELF directly (checked when the switch was made).

Patches in `kirby64.toml` (hooks/stubs; see the comments there): overlay
registration on `dma_overlay_load`; `auThreadMain`'s two direct AI_LEN
register loads served by the host's AI model (`halberd_ai_len_read`, see
"Audio" below); yields in three busy-wait loops; `tamper_check_ovl20`,
`check_sp_imem`, `check_sp_dmem` and the debugger putchar `func_800A4414`
stubbed.
`func_800F88A0` (a copier check reading RDRAM 0x200 through KSEG1) runs
unpatched: before the entrypoint the host puts back what IPL3 leaves in low
RDRAM and maps a read-only KSEG1 view of that page
(`halberd_boot_low_rdram`, `src/game_registration.cpp`).

By hand:

    recomp/deps.sh                       # third_party/{N64Recomp,N64ModernRuntime,rt64}
    cmake -S recomp -B recomp/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    ninja -C recomp/build halberd-recomp

CMake options:

| option | default | meaning |
|---|---|---|
| `HALBERD_DEPS_DIR` | `../third_party` | where the pinned clones live |
| `HALBERD_RECOMPILED_FUNCS_DIR` | `recomp/RecompiledFuncs` | N64Recomp output for the game |
| `HALBERD_RSP_GENERATED_DIR` | `recomp/rsp/generated` | RSPRecomp output (`aspMain.cpp`) |
| `HALBERD_ALLOW_STUB_FUNCS` | `ON` | link the stub table when the slot is empty (else fail) |
| `HALBERD_FORCE_STUB_FUNCS` | `OFF` | always link the stub (host-only build) |
| `HALBERD_WINDOWS_CONSOLE` | `OFF` | Windows: a console program instead of a windowed one |

### Portable downloads

    recomp/tools/package.py --build-dir recomp/build [--out DIR] [--appimage]

packages a full build (with game code) as the download for the system it
runs on, the way RecompLauncher installs recomps -- portable, no installer,
no administrator rights:

| system | file | contents |
|---|---|---|
| Windows | `HALBERD-v<ver>-Windows-x64.zip` | `halberd-recomp.exe`, `SDL2.dll`, `dxcompiler.dll`, `dxil.dll` |
| Linux | `HALBERD-v<ver>-Linux-x64.tar.xz` (+ `.AppImage` with `--appimage`, needs `appimagetool`) | `halberd-recomp`, `lib/libSDL2-2.0.so.0` (found through the binary's `$ORIGIN/lib` runpath) |
| macOS | `HALBERD-v<ver>-macOS-arm64.zip` | `HALBERD.app` (Homebrew's SDL2/SDL3 dylibs in `Contents/Frameworks`, ad-hoc signed, not notarized) |

each with `recomplauncher.json`, `README.txt` (`dist/README.txt`: how to
play), `COPYING` and `licenses/` at the top. `recomplauncher.json` is
RecompLauncher's manifest: the player picks the ROM on the launcher's setup
screen (`.z64`/`.v64`/`.n64`, checked by its cartridge ID `K4`), the
launcher starts the program with `--rom=<that file>`, saves are
`{data}/saves`. It validates against RecompLauncher's published schema.

The ROM is never part of a download, but the program in it is the build it
was given: compiled from code generated from the ROM of whoever built it,
as with every N64 recompilation's releases. `package.py` refuses a
host-only build unless `--allow-stub`, which CI uses to test the packaging
on all three systems (it unpacks each package and runs the program from
it). For a Linux download that runs on older distributions, build on the
oldest one to support (e.g. Ubuntu 22.04, glibc 2.35): the binary needs the
glibc it was built against or newer.

### Making a release

Releases are built by someone who owns the game, from their own ROM; the
ROM itself is never uploaded anywhere.

1. Set the version in `src/halberd.hpp` (`kVersion`, e.g. `0.2.0`) and
   commit; tag that commit `v0.2.0`.
2. On each system (Windows x64, Linux x64, macOS arm64), at that tag:
   `recomp/build.sh /path/to/your/rom.z64` (or the Windows steps under
   "Other platforms"), then `recomp/tools/package.py --build-dir
   recomp/build` (Linux: add `--appimage` with `appimagetool` installed).
   Build the Linux one on Ubuntu 22.04 (or a container of it) so it runs
   on older distributions too. Its SDL2 (2.0.20) is too old for RT64, so
   first run `sudo recomp/tools/build-sdl2.sh`, which builds SDL2 2.30.11
   (checksum-pinned) into `/usr/local`; the download then carries that SDL2.
   CI's "Ubuntu 22.04" job does the same, host only.
3. Create a GitHub release for the tag, attach the files from
   `recomp/gen/dist/` exactly as named, and say what changed. A GitHub
   pre-release is offered as a beta by RecompLauncher.
4. To be listed on RecompLauncher, send in the repository at
   <https://recomplauncher.com/submit>; it installs from these releases and
   reads `recomplauncher.json` from each file.

### Installing (Linux)

    cmake --install recomp/build --prefix ~/.local      # or /usr/local with sudo

installs `bin/halberd-recomp`, `share/doc/halberd-recomp/` (this README,
HALBERD's `COPYING`, and under `licenses/` the licences of everything linked
into the binary: N64ModernRuntime, N64Recomp, RT64 and their bundled
libraries, toml++), and a desktop entry plus icon
(`share/applications/halberd-recomp.desktop`,
`share/icons/hicolor/scalable/apps/halberd-recomp.svg`; the icon is original
artwork, no game assets). The dependencies' own install rules (zstd headers
and the like) are excluded. The game code is compiled into the binary; the
ROM is not installed and never needed at build time except to generate the
game code; a build still asks every player for their own ROM at start. `recomp/tools/ci-linux.sh` checks the install step.

### Other platforms

The host builds and runs on Linux, Windows and macOS. Every change to
`recomp/` builds it on all three in CI (`.github/workflows/recomp-host.yml`)
as a **host-only** build -- stub game code, no ROM -- and runs the same
checks on each: `generate.py --check`, `--version`, `settings.toml` written to a fresh data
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

**Not verified anywhere but Linux:** the game itself (game code is only
generated and run on Linux so far), any GPU (all CI is software rendering),
D3D12 or Metal drawing a frame, audio output, controllers, fullscreen,
resizing the window on macOS (Zelda64Recomp patches SDL's Metal view so it
does not resize the layer itself; HALBERD does not). If D3D12 misbehaves on
a Windows GPU, `[graphics] api = "vulkan"` selects the path CI does check.

**Game code for Windows and macOS** is generated natively, the same way as
on Linux: `python recomp/tools/generate.py C:\path\to\baserom.us.z64`
(before configuring). It builds N64Recomp and RSPRecomp with CMake's default
generator the first time. Running it with a ROM has only been done on Linux
so far; CI runs `generate.py --check` on all three systems. The output is
plain C/C++ with nothing specific to the machine that made it, so
`RecompiledFuncs/` and `rsp/generated/` from another machine also work
(`-DHALBERD_RECOMPILED_FUNCS_DIR=...`, `-DHALBERD_RSP_GENERATED_DIR=...`);
like everything generated from the ROM they must not be committed or shared.
`--version` says which game code and audio microcode were linked.

**Windows** (x64):

1. Visual Studio 2022 with "Desktop development with C++" (its CMake tools
   bring CMake and Ninja) and "C++ Clang tools for Windows" (clang-cl,
   lld-link), Python 3, Git for Windows.
2. In Git Bash: `recomp/deps.sh` (it enables long paths for its own git
   commands; rt64's submodules include SDL2 2.26.3 and DXC for Windows).
3. In an "x64 Native Tools Command Prompt for VS 2022":

       python recomp\tools\generate.py C:\path\to\baserom.us.z64
       cmake -S recomp -B recomp\build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
             -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
       ninja -C recomp\build halberd-recomp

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

`recomp/tools/ci-windows.sh` runs the host-only version of steps 3 and 4
from Git Bash inside such a developer environment.

**macOS** (Apple silicon; Intel untried):

1. Xcode (Apple clang and the Metal compiler: `xcrun -sdk macosx metal`
   must work; from Xcode 26 it is a separate download, `xcodebuild
   -downloadComponent MetalToolchain`), Homebrew `cmake ninja sdl2`.
2. `recomp/build.sh /path/to/baserom.us.z64` (deps, game code, build; not
   run in CI on macOS), or `recomp/deps.sh`, `recomp/tools/generate.py ROM`
   and the CMake/Ninja commands of "By hand" with the default compilers
   (`tools/ci-macos.sh` does the host-only version).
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
the Windows DLLs; the stub table is detected through CMake
(`HALBERD_STUB_FUNCS`) instead of a weak symbol.

## Dependencies

Pinned in `deps.sh` (and nowhere else), cloned with submodules into
`third_party/` (gitignored), used unmodified:

| project | commit | license |
|---|---|---|
| N64Recomp | `598ce2080004a5672d604dceadbda436045307b7` | MIT |
| N64ModernRuntime | `e4342ae030a9d94aa97a81aafd3368ed7daa74df` | GPL-3.0 |
| rt64 | `d9817c68ffd7328cd0af383af124971489366e18` | MIT |

N64ModernRuntime carries its own N64Recomp submodule at the same commit
(`598ce20`); the build uses that one's `include/recomp.h`. The standalone
N64Recomp clone only provides the `N64Recomp` and `RSPRecomp` tools.

Why `third_party/` and not git submodules: `third_party/` is already where
`build.sh` keeps the native port's pinned dependencies, it is gitignored, and
rt64's recursive submodules are large (≈1 GB with DXC binaries); a plain
`git clone` of HALBERD stays small and `build.sh` for the native port is
unaffected.

## Layout

    .github/workflows/recomp-host.yml   CI: host-only build + smoke test (Linux, Windows, macOS)
    recomp/
      CMakeLists.txt          RecompiledFuncs lib + runtime + RT64 -> halberd-recomp
      build.sh, deps.sh       one-line build; dependency pins
      kirby64.toml            N64Recomp config for the game (generator side)
      symbols/                function and data symbols (names, addresses, sizes)
      tools/generate.py       ROM + symbols -> RecompiledFuncs/, rsp/generated/
      tools/package.py        a build -> portable download (zip / tar.xz / .app)
      tools/export_symbols.sh maintainers: decomp ELF -> symbols/
      tools/gen_stub_funcs.py stub RecompiledFuncs for host-only builds
      rsp/aspMain.toml        RSPRecomp config for n_aspMain
      rsp/gen_aspmain.sh      generate.py --rsp-only (old command line)
      tools/ci-linux.sh       host-only build + smoke test (what CI runs)
      tools/ci-windows.sh     the same on Windows (Git Bash, clang-cl)
      tools/ci-macos.sh       the same on macOS
      dist/                   desktop entry, icon, README.txt for downloads
      src/                    the host application
        main.cpp              arguments, ROM, recomp::Configuration, SDL window
        settings.cpp          settings.toml: defaults, parsing, validation
        game_registration.cpp the only file that touches the generated code
        rt64_context.cpp      RT64 as ultramodern's RendererContext
        s2dex_bg_copy.cpp     G_BG_COPY of 4/8-bit images as RDP commands (see Graphics)
        frame_margins.cpp     repaints the 10-pixel margins after RT64 recreates targets
        input.cpp             keyboard/controllers -> N64 ports 1-4, hotkeys
        input_script.cpp      KIRBY_INPUT_SCRIPT
        test_pads.cpp         HALBERD_TEST_PADS (virtual controllers for tests)
        app_icon.cpp          the window icon
        audio.cpp             AI model (AI_LEN, DMA FIFO) + SDL output
        rsp_ucode.cpp         M_AUDTASK -> aspMain (or silent completion)
        rom.cpp, sha1.cpp     finding and checking the ROM
        rom_picker.cpp        asking for the ROM / showing errors in a window
        menu.cpp              the in-game settings menu (pages, theme, live changes)
        menu_render.cpp       draws it through RT64's render hook (ImGui backends)
      RecompiledFuncs/        GENERATED, gitignored
      rsp/generated/          GENERATED, gitignored
      gen/                    scratch of generate.py / export_symbols.sh, gitignored

## The RecompiledFuncs slot

This is the contract between the generator (`tools/generate.py` /
N64Recomp) and the host.

**Directory.** `recomp/RecompiledFuncs/` (override with
`-DHALBERD_RECOMPILED_FUNCS_DIR`). It is N64Recomp's `output_func_path`.

**Files.** All of these must be present, or the build falls back to the stub:

| file | from N64Recomp | used by |
|---|---|---|
| `funcs.h` | declarations of every recompiled function | the C files, `recomp_overlays.inl` |
| `lookup.cpp` | `gpr get_entrypoint_address()`, `const char* get_rom_name()` | `src/game_registration.cpp` |
| `recomp_overlays.inl` | `section_table`, `num_sections`, `overlay_sections_by_index` | `src/game_registration.cpp` (included there, once) |
| `funcs_*.c` (any `*.c` / `*.cpp`) | the code | compiled into the `RecompiledFuncs` static library |

Every `*.c` and `*.cpp` in the directory is compiled (CMake glob with
`CONFIGURE_DEPENDS`, so regenerating with a different file count just needs
`ninja` again). `recomp_overlays.inl` is *not* compiled on its own.

**Symbols the host links against.**

- `extern "C" void recomp_entrypoint(uint8_t* rdram, recomp_context* ctx)` —
  N64Recomp gives this name to the function at `[input] entrypoint` whose ROM
  address is 0x1000. For Kirby 64 that is `EntryPoint`, VRAM `0x80000400`,
  ROM `0x1000` (the main segment). The ROM header says `0x80100400`; CIC-6103
  boot code subtracts 0x100000, so `0x80000400` is right.
- `gpr get_entrypoint_address()` (C++ linkage) — must return `0x80000400`.
  librecomp DMAs ROM `0x1000..0x101000` there and registers the sections in
  that range before calling the entrypoint.
- `SectionTableEntry section_table[]`, `const size_t num_sections`,
  `int overlay_sections_by_index[]` — passed to
  `recomp::overlays::register_overlays()`.
- Must **not** define `halberd_recompiled_funcs_stub` (that marks the stub).

The export, event and manual-patch tables N64Recomp emits with
`allow_exports` are not consumed: there is no mod support.

**libultra.** Functions N64Recomp knows as libultra (osContInit, osEeprom*,
osSpTask*, osVi*, …) are emitted as calls to `<name>_recomp`, which
N64ModernRuntime implements. `gen/runtime_funcs_required.txt` lists the ones
this game needs. If one is missing the link fails naming it; provide it in
`recomp/src/` — never by editing the runtime.

**Game registration** (`src/game_registration.cpp`, `make_game_entry`):
game id `kirby64.n64.us.1.0`, save type **EEPROM 16 Kbit** (`Eep16k`:
`src/ovl1/save_file.c` writes its 0x58-byte files, via the `osEeprom*` calls
in `src/main/contpad.c`, at blocks 2, 13, 24 and backups at 130, 141, 152
(`D_800D5150`/`D_800D5157`), beyond the 64 blocks of a 4 Kbit part), no
mods, ROM hash computed at run time from the sha1-verified ROM.

**Stub.** With the slot empty, CMake runs `tools/gen_stub_funcs.py` into
`<build>/RecompiledFuncsStub/`: the same four files with one section and a
`recomp_entrypoint` that prints `no game code` and exits 3. That proves the
host side (window, RT64, ROM loading, runtime start) without generated code.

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

`rsp/aspMain.toml` recompiles the text at IMEM `0x04001080` (rspboot loads
the ucode at IMEM+0x80). The command handlers are reached only through the
16-entry halfword jump table at the start of the data segment, listed as
`extra_indirect_branch_targets`; `generate.py` re-reads the table from the
ROM and refuses to run if it differs. The data segment itself is DMA'd into
DMEM by librecomp at task start.

    recomp/tools/generate.py --rsp-only /path/to/baserom.us.z64   # -> rsp/generated/aspMain.cpp

When `rsp/generated/aspMain.cpp` exists CMake compiles it in
(`HALBERD_HAVE_ASPMAIN`) and audio tasks run it. Without it, audio tasks
complete immediately and silence of the right length is queued, so the
game's audio thread keeps its timing (`--version` says which).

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
+ RT64 only), `--quit-after-frames N` (`$HALBERD_QUIT_AFTER_FRAMES`),
`--data-dir DIR`, `--settings FILE` (another settings file; created with the
defaults if missing), `--fullscreen` / `--windowed` (override the setting
for one run). Exit codes: 0 ok, 1 renderer failed, 2 usage or ROM error,
3 no game code (stub build), 4 a KIRBY_INPUT_SCRIPT wait step timed out.

The log goes to standard output. When there is nowhere for it to go (a
windowed Windows build started from Explorer or a launcher, a macOS app
started from Finder, any program whose output is `/dev/null`) it goes to
`halberd.log` in the data directory instead, replaced on every start.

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
| `[graphics]` | RT64's user options: `api` (`auto`/`vulkan`/`d3d12`/`metal`); `resolution` (`window`: smallest multiple of 240 lines covering the window, `original`: 240 lines, `manual`: 240 x `resolution_scale`, 1-32); `supersampling` (1-8, with `original`/`manual`); `msaa` (`none`/`2x`/`4x`/`8x`); `aspect_ratio` (`original` 4:3, `expand` = widescreen, `manual` = `aspect_ratio_target`, a number or `"16:9"`); `filtering` (`pixel_scaling`/`linear`/`nearest`); `upscale_2d` (`scaled_only`/`all`/`original`); `three_point_filtering` (true); `refresh_rate` (`original`/`display`/`manual` + `refresh_rate_target`; above 30/60 RT64 generates in-between frames); `color_format` (`auto`/`standard`/`high`); `display_buffering` (`triple`/`double`) |
| `[audio]` | `volume` (0-100, default 100) |
| `[input]` | `keyboard_port` (1-4, 0 = no keyboard; 1); `controllers_share_keyboard_port` (true); `connected_ports` (`"auto"` or 1-4; see Controllers) |
| `[keyboard]` | one list of SDL key names per N64 control: `a b z start l r dpad_up dpad_down dpad_left dpad_right c_up c_down c_left c_right stick_up stick_down stick_left stick_right`, e.g. `start = ["Return", "Space"]` |
| `[controller]` | the same controls as SDL game-controller names (`"a"`, `"start"`, `"leftshoulder"`, `"lefttrigger"`, `"righty-"`, ...); `stick` (`left`/`right`/`none`); `deadzone` (0.12, radial, rescaled); `axis_threshold` (0.5, for triggers and stick directions bound to buttons); `rumble` (0-100) |
| `[hotkeys]` | `fullscreen` (`["F11", "Alt+Return"]`), `quit` (`["Ctrl+Q"]`); modifiers `Ctrl+ Alt+ Shift+ Gui+` |

Not exposed: RT64's extended-display-list aspect setting (`extAspectRatio`;
Kirby 64 does not use RT64's extended GBI, so it would do nothing), present
wait and hardware resolve (driver workarounds), developer mode
(`HALBERD_RT64_DEVELOPER=1`). With `aspect_ratio = "expand"` RT64 widens the
3D view, but the game's full-screen 2D images (title screen, menus) are
stretched to the window (`original` keeps them 4:3). After the window
changes shape, the host repaints the margins for a few frames
(`src/frame_margins.cpp`), so no leftover pixels remain beside the picture;
a storybook cutscene border that is on screen during the resize is not
redrawn until the next cutscene.

### In-game menu

Escape or a controller's Back button opens a settings menu over the game
(`src/menu.cpp`), in the game's colours; the same key closes it, as do B (C
on the keyboard) and "Resume". Pages: **Graphics** (fullscreen, vsync,
resolution, supersampling, MSAA, texture filtering, three-point filtering,
2D upscaling, colour precision; graphics API and buffering apply after a
restart), **Enhancements** (aspect ratio / widescreen, frame rate above 30
fps through RT64's frame interpolation, RT64's experimental path tracer),
**Audio** (volume), **Controls** (stick, deadzone, rumble, keyboard player;
controller ports after a restart), **General** (version, data folder, quit).
Every other change takes effect while the game runs: RT64 options are
applied on the graphics thread the way a configuration update is, volume
and controller options at once. When the menu closes, the settings that
changed are written to `settings.toml` -- only those lines, so comments and
everything else in the file stay. Key and button remapping stays in
`settings.toml`.

Mouse, keyboard (arrows, Enter or X to choose, C back, A / S switch pages)
and controller (D-pad or stick, A, B, L / R) all work. While the menu is
open the game keeps running but sees no keyboard or controller input, so
pause the game first (START) if Kirby is in danger.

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
layout. Remap in `[keyboard]`.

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
trigger = Z, D-pad, left stick; right stick and Y / B = C buttons. Remap in
`[controller]`.

Up to four controllers play on N64 ports 1-4: each takes the lowest free
port when it connects (hotplug) and keeps it until unplugged. The keyboard
plays on port 1, together with the first controller (set
`controllers_share_keyboard_port = false` to start controllers at port 2, or
move the keyboard with `keyboard_port`).

Kirby 64 counts its controllers once, at boot, as on the console
(`osContInit` in `src/main/contpad.c`: `gValidControllerCount`), and the
mini-game menu offers that many players. With `connected_ports = "auto"`
the game sees the keyboard's port plus every controller plugged in when it
starts (controllers are opened before the game boots); a port the game
counted stays connected while its controller is unplugged, so players never
shift. To plug controllers in after starting, set `connected_ports` to the
number of players (4 for four-player mini-games).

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
  `src/test_aids.cpp` says exactly what is written where; the hooks are the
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

`.github/workflows/recomp-host.yml` builds the host only (stub game code; no
ROM) on Ubuntu and runs `recomp/tools/ci-linux.sh`: `generate.py --check`, `--version`,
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

- Host-only build (`HALBERD_FORCE_STUB_FUNCS=ON`): configures, builds,
  `--renderer-test` initialises RT64 on `llvmpipe` and presents the
  pre-boot clear; with the ROM it reaches the entrypoint and exits 3.
- Full build (RecompiledFuncs from `tools/generate.py` + recompiled
  n_aspMain): HAL/Nintendo logos, title, file select (EEPROM save written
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
