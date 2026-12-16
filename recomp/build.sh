#!/usr/bin/env bash
# One-line build of halberd-recomp (Linux; macOS with Homebrew's sdl2 and
# ninja also works. Windows: see README.md, "Other platforms").
#
#   recomp/build.sh [ROM]
#
# 1. fetches the pinned dependencies into third_party/ (recomp/deps.sh);
# 2. if a ROM is given, generates the game code and the audio microcode from
#    it (tools/generate.py: N64Recomp with the committed symbol file, and
#    RSPRecomp) -- nothing else is needed, and unchanged files are kept;
# 3. configures and builds recomp/build/halberd-recomp.
#
# The game code is built as a module next to the program
# (build/halberd-game.so). Without game code in RecompiledFuncs/ only the
# program is built, and it reports that the game code is not built yet.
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

# Game code and audio microcode, from the ROM (tools/generate.py). Without a
# ROM the build uses what RecompiledFuncs/ already holds, or is host only.
if [ -n "$ROM" ]; then
  CMAKE_GENERATOR=Ninja CC="$CC" CXX="$CXX" python3 "$HERE/tools/generate.py" "$ROM"
elif [ ! -s "$HERE/RecompiledFuncs/funcs.h" ]; then
  echo "warning: no ROM given and no generated game code --" >&2
  echo "         this will be a HOST-ONLY build (pass the ROM: recomp/build.sh baserom.us.z64)." >&2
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
