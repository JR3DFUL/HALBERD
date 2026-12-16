#!/usr/bin/env bash
# One-line build of halberd-recomp (Linux; macOS with Homebrew's sdl2 and
# ninja also works. Windows: see README.md, "Other platforms").
#
#   recomp/build.sh
#
# 1. fetches the pinned dependencies into third_party/ (recomp/deps.sh);
# 2. configures and builds recomp/build/halberd-recomp.
#
# No ROM is needed to build: the program recompiles the game from the ROM
# it is given when it starts.
#
# Host packages (Debian/Ubuntu): cmake ninja-build clang lld python3
#   libsdl2-dev libvulkan-dev libgtk-3-dev (nativefiledialog in RT64)
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
BUILD=${HALBERD_RECOMP_BUILD_DIR:-$HERE/build}
JOBS=${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}
CC=${CC:-clang}
CXX=${CXX:-clang++}

"$HERE/deps.sh" "$ROOT/third_party"

cmake -S "$HERE" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}" \
  -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" \
  -DHALBERD_DEPS_DIR="$ROOT/third_party"
ninja -C "$BUILD" -j"$JOBS" halberd-recomp

echo
echo "built $BUILD/halberd-recomp"
echo "run:  $BUILD/halberd-recomp /path/to/your/kirby64.z64   (or with no argument: it asks)"
