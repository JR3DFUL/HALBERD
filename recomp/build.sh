#!/usr/bin/env bash
# One-line build of halberd-recomp (Linux; macOS with Homebrew's sdl2 and
# ninja also works. Windows: see README.md, "Other platforms").
#
#   recomp/build.sh [ROM]
#
# 1. fetches the pinned dependencies into third_party/ (recomp/deps.sh);
# 2. if recomp/RecompiledFuncs/ is empty (or HALBERD_REGENERATE=1) and the
#    decomp has been built ($KIRBY64_DECOMP, default ../kirby64_decomp, with
#    build/kirby.us.z64), builds N64Recomp and runs tools/generate.sh, which
#    only reads the decomp checkout and never writes into it;
# 3. if a ROM is given, recompiles the audio microcode (rsp/gen_aspmain.sh);
# 4. configures and builds recomp/build/halberd-recomp.
#
# Without game code in RecompiledFuncs/ the build is HOST ONLY: it links a
# stub function table and stops at the game entrypoint with "no game code".
#
# Host packages (Debian/Ubuntu): cmake ninja-build clang lld python3
#   libsdl2-dev libvulkan-dev libgtk-3-dev (nativefiledialog in RT64)
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ROM=${1:-}
BUILD=${HALBERD_RECOMP_BUILD_DIR:-$HERE/build}
JOBS=${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}
CC=${CC:-clang}
CXX=${CXX:-clang++}

"$HERE/deps.sh" "$ROOT/third_party"

# Game code: N64Recomp over our decomp's ELF (tools/generate.sh). Runs when
# RecompiledFuncs/ is empty or HALBERD_REGENERATE=1, and the decomp's build
# exists; otherwise the build below is host only. The decomp is read only.
N64R_DIR="$ROOT/third_party/N64Recomp"
DECOMP=${KIRBY64_DECOMP:-$ROOT/../kirby64_decomp}
if [ "${HALBERD_REGENERATE:-0}" = 1 ] || [ ! -s "$HERE/RecompiledFuncs/funcs.h" ]; then
  if [ -f "$DECOMP/build/kirby.us.z64" ]; then
    if [ ! -x "$N64R_DIR/build/N64Recomp" ]; then
      cmake -S "$N64R_DIR" -B "$N64R_DIR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX"
      ninja -C "$N64R_DIR/build" -j"$JOBS" N64Recomp
    fi
    KIRBY64_DECOMP="$DECOMP" JOBS="$JOBS" "$HERE/tools/generate.sh"
  else
    echo "warning: no $DECOMP/build/kirby.us.z64 (the decomp is not built) --" >&2
    echo "         skipping game code generation;" >&2
    echo "         this will be a HOST-ONLY build (see README, 'Game code')." >&2
  fi
fi

if [ -n "$ROM" ]; then
  "$HERE/rsp/gen_aspmain.sh" "$ROM" || echo "warning: aspMain recompilation failed; audio will be silent" >&2
fi

cmake -S "$HERE" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}" \
  -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" \
  -DHALBERD_DEPS_DIR="$ROOT/third_party"
ninja -C "$BUILD" -j"$JOBS" halberd-recomp

echo
echo "built $BUILD/halberd-recomp"
if [ -n "$ROM" ]; then
  echo "run:  $BUILD/halberd-recomp $ROM"
else
  echo "run:  $BUILD/halberd-recomp /path/to/baserom.us.z64"
fi
