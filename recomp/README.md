# halberd-recomp — statically recompiled Kirby 64

`recomp/` builds `halberd-recomp`, a PC build of Kirby 64: The Crystal Shards
(US) made by static recompilation. The game's MIPS code is translated to C by
N64Recomp from **our own decomp** (`kirby64_decomp`), compiled natively, and
run on N64ModernRuntime (libultra reimplemented on the host) with RT64
drawing the game's display lists. This directory is the host application plus
the slot the generated code drops into. The native port (`src/pc`, `tools/pc`,
`Makefile.pc`, `port/`) is separate and unaffected.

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
project: every symbol and every address comes from our decomp and its
`kirby64.yaml`.

## License

HALBERD is GPL-3.0 (`../COPYING`). The executable links N64ModernRuntime
(GPL-3.0), RT64 (MIT) and N64Recomp's headers (MIT). Files adapted from
Zelda64Recomp (GPL-3.0) say so in their header.

## Build and run

    recomp/build.sh [/path/to/baserom.us.z64]
    recomp/build/halberd-recomp /path/to/baserom.us.z64

`build.sh` fetches the pinned dependencies (`deps.sh`), recompiles the audio
microcode when given the ROM (`rsp/gen_aspmain.sh`), and configures and builds
with CMake + Ninja. Host packages (Debian/Ubuntu): `cmake ninja-build clang
lld python3 libsdl2-dev libvulkan-dev libgtk-3-dev`. A Vulkan driver is
required (Mesa lavapipe works for headless testing).

Without game code in `RecompiledFuncs/` the build is **host only**: it links
a stub function table and stops at the game entrypoint (see below).

### Game code

`build.sh` produces the game code itself when `RecompiledFuncs/` is empty (or
`HALBERD_REGENERATE=1`): it builds the pinned N64Recomp tool and runs
`tools/generate.sh`. That needs the decomp set up first:

- `kirby64_decomp` checked out next to HALBERD (or `KIRBY64_DECOMP=/path`),
  with `baserom.us.z64` in its root;
- its toolchain ready: MIPS binutils/gcc (`mips-linux-gnu-*`),
  `make -C tools` in the decomp, and `uv sync`.

`generate.sh` then extracts assets and runs splat on first use, builds the
decomp with `tools/decomp/mk.sh`, checks the ROM is byte-exact, relinks the
same objects with `--emit-relocs` into `<decomp>/build/recomp/kirby.us.elf`
(the real ELF and ROM are untouched; the loaded bytes are compared), checks
`kirby64.toml` against that ELF, and runs N64Recomp. Options: `--no-build`
(skip the decomp build), `N64RECOMP=` (tool path), `JOBS=`. When the decomp
changes so that a hand-kept function size or the overlay table in
`kirby64.toml` no longer matches, it stops and prints the exact lines to
paste. Output: 6403 function bodies, main + 20 overlays, no unresolved jumps.
Neither the ELF nor the generated C may be committed (both derive from the
ROM).

Patches in `kirby64.toml` (hooks/stubs; see the comments there): overlay
registration on `dma_overlay_load`; `auThreadMain`'s two direct AI_LEN
register loads served by the host's AI model (`halberd_ai_len_read`, see
"Audio" below); yields in three busy-wait loops; `tamper_check_ovl20`,
`check_sp_imem`, `check_sp_dmem` and the debugger putchar `func_800A4414`
stubbed. As decomp functions get proper C, these are the places to revisit.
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

    recomp/
      CMakeLists.txt          RecompiledFuncs lib + runtime + RT64 -> halberd-recomp
      build.sh, deps.sh       one-line build; dependency pins
      kirby64.toml            N64Recomp config for the game (generator side)
      tools/generate.sh       decomp ELF -> RecompiledFuncs/ (generator side)
      tools/gen_stub_funcs.py stub RecompiledFuncs for host-only builds
      rsp/aspMain.toml        RSPRecomp config for n_aspMain
      rsp/gen_aspmain.sh      ROM -> rsp/generated/aspMain.cpp
      src/                    the host application
        main.cpp              arguments, ROM, recomp::Configuration, SDL window
        game_registration.cpp the only file that touches the generated code
        rt64_context.cpp      RT64 as ultramodern's RendererContext
        input.cpp             keyboard/controller -> N64 pad
        input_script.cpp      KIRBY_INPUT_SCRIPT
        audio.cpp             AI model (AI_LEN, DMA FIFO) + SDL output
        rsp_ucode.cpp         M_AUDTASK -> aspMain (or silent completion)
        rom.cpp, sha1.cpp     finding and checking the ROM
      RecompiledFuncs/        GENERATED, gitignored
      rsp/generated/          GENERATED, gitignored
      gen/                    GENERATED by tools/generate.sh, gitignored

## The RecompiledFuncs slot

This is the contract between the generator (`tools/generate.sh` /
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
`extra_indirect_branch_targets`; `gen_aspmain.sh` re-reads the table from the
ROM and refuses to run if it differs. The data segment itself is DMA'd into
DMEM by librecomp at task start.

    recomp/rsp/gen_aspmain.sh /path/to/baserom.us.z64   # -> rsp/generated/aspMain.cpp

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

ROM lookup order: the command-line argument; `$KIRBY_ROM`;
`baserom.us.z64`, `kirby64.us.z64`, `kirby64.z64`, … next to the binary,
then in the working directory; the copy librecomp stored in the data
directory on an earlier run. `.z64`, `.v64` and `.n64` byte orders are
accepted; the sha1 must be `6cea2d46b929a3bb347b060a77fccc83526fb855`.

Data directory (stored ROM, `saves/`, runtime config): `--data-dir`,
`$HALBERD_DATA_DIR`, `$XDG_DATA_HOME/halberd-recomp`, or
`~/.local/share/halberd-recomp`.

Keys (same as the native port): Return = START, X / C / Z = A / B / Z,
arrows = D-pad (**this moves Kirby**), WASD = stick, I J K L = C up / left /
down / right, A / S = L / R. Game controllers: A = A, X = B, Start, LB/RB =
L/R, triggers = Z, D-pad, left stick; right stick and Y / B = C buttons.

Options: `--help`, `--version`, `--renderer-test[=SECONDS]` (no ROM: window
+ RT64 only), `--quit-after-frames N` (`$HALBERD_QUIT_AFTER_FRAMES`),
`--data-dir DIR`, `--fullscreen`. Exit codes: 0 ok, 1 renderer failed,
2 usage or ROM error, 3 no game code (stub build).

### Scripted input (headless runs)

    KIRBY_INPUT_SCRIPT="<frame>:<buttons>[:<hold>],..."

`<frame>` counts VIs (60/s) since the game started; `<buttons>` is
`A B Z START L R DUP DDOWN DLEFT DRIGHT CUP CDOWN CLEFT CRIGHT NONE`, joined
with `+`, plus `SR SL SU SD` for full stick deflection and `QUIT` to end the
run (exit 0); `<hold>` defaults to 6 frames. Scripted input is ORed with real
input. `KIRBY_INPUT_SCRIPT=autostart` presses START, D-LEFT, A in turn, one a
second, from frame 120: START and A get through logos, title and file select,
and the D-LEFT answers the yes/no prompts (instructions, world 1-1 cutscene)
with "no" so they do not loop. It reaches level 1-1 in about 17 seconds and
then keeps cycling, so inside the level START opens and A closes the pause
menu ("Continue / Try Again") every three seconds: screenshots taken on a
three-second grid all land on the pause screen. To play past that point,
write the timeline out instead, e.g. the autostart cycle up to frame 900
followed by movement. Example timeline:

    KIRBY_INPUT_SCRIPT="300:START,420:A,600:DRIGHT:120,900:QUIT" halberd-recomp rom.z64

### Headless (CI)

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
- Full build (RecompiledFuncs from `tools/generate.sh` + recompiled
  n_aspMain): HAL/Nintendo logos, title, file select (EEPROM save written
  to `saves/kirby64.n64.us.1.0.bin`, 2 KiB), level 1-1 with the HUD; graphics
  ≈30 tasks/s in menus and ≈19/s in level 1-1 on lavapipe (not compared
  against hardware), audio every VI, controller read every VI.
- Playable: a scripted run walks Kirby through the start of 1-1, jumps,
  floats, inhales, and meets Waddle Dees, N-Zs and a Bronto Burt; contact
  damage drains the health bar as on hardware. Checked from a video of the
  Xvfb display (`ffmpeg -f x11grab`), not only from the task counters.
- Known issue: in the intro and story cutscenes the decorative border
  around the picture renders as noise (the picture itself is correct). Not
  yet investigated; could be RT64, the host, or generated code.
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
