#!/usr/bin/env bash
# One-line build of halberd-recomp (Linux).
#
#   recomp/build.sh [ROM]
#
# 1. fetches the pinned dependencies into third_party/ (recomp/deps.sh);
# 2. if a ROM is given and the RSP recompiler is built, recompiles the audio
#    microcode (rsp/gen_aspmain.sh);
# 3. configures and builds recomp/build/halberd-recomp.
#
# Game code comes from recomp/RecompiledFuncs/ (N64Recomp output, see
# README.md). When that directory is empty the build is HOST ONLY: it links a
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
JOBS=${JOBS:-$(nproc)}
CC=${CC:-clang}
CXX=${CXX:-clang++}

"$HERE/deps.sh" "$ROOT/third_party"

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
