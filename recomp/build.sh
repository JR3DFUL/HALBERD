#!/usr/bin/env bash
# One-line build of halberd-recomp (Linux; macOS with Homebrew's sdl2 and
# ninja also works. Windows: see README.md, "Other platforms").
#
#   recomp/build.sh
#
# 1. fetches the pinned dependencies into third_party/ (recomp/deps.sh);
# 2. makes librashader, which the shader filters need, in
#    third_party/librashader-lib (tools/librashader.sh: built from source on
#    Linux, a few minutes the first time; downloaded on macOS). If that
#    fails, HALBERD is built without shader filters;
# 3. configures and builds recomp/build/halberd-recomp.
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

echo "== librashader, for the shader filters (a few minutes the first time)"
LIBRASHADER=""
lrs_log=$(mktemp)
if CC="$CC" CXX="$CXX" "$HERE/tools/librashader.sh" "$ROOT/third_party/librashader-lib" 2>&1 | tee "$lrs_log"; then
  LIBRASHADER=$(tail -1 "$lrs_log")
fi
rm -f "$lrs_log"
if [ -z "$LIBRASHADER" ] || [ ! -f "$LIBRASHADER" ]; then
  LIBRASHADER=""
  echo "warning: librashader could not be made (see above); HALBERD is built without shader filters" >&2
fi

cmake -S "$HERE" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}" \
  -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" \
  -DHALBERD_DEPS_DIR="$ROOT/third_party" \
  -DHALBERD_LIBRASHADER="$LIBRASHADER"
ninja -C "$BUILD" -j"$JOBS" halberd-recomp

echo
echo "built $BUILD/halberd-recomp"
echo "run:  $BUILD/halberd-recomp /path/to/your/kirby64.z64   (or with no argument: it asks)"
