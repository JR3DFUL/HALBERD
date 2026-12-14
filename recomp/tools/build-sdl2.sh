#!/usr/bin/env bash
# Build and install SDL2 2.30.11 from source, for building HALBERD on an
# older Linux whose own SDL2 is too old: RT64 needs SDL 2.26 or newer
# (SDL_GetWindowSizeInPixels), and Ubuntu 22.04 -- the baseline for a
# portable Linux download -- ships 2.0.20. tools/package.py then bundles this
# SDL2 in the download's lib/.
#
#   recomp/tools/build-sdl2.sh [PREFIX]        (default /usr/local; run as root
#                                               or with sudo for a system prefix)
#
# Ubuntu 22.04 packages for a full-featured SDL (X11, Wayland, PulseAudio,
# PipeWire, ALSA, controllers): cmake ninja-build clang curl ca-certificates
#   libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev
#   libxss-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev
#   libdecor-0-dev libdbus-1-dev libudev-dev libpulse-dev libpipewire-0.3-dev
#   libasound2-dev
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

VERSION=2.30.11
SHA256=8b8d4aef2038533da814965220f88f77d60dfa0f32685f80ead65e501337da7f
URL=https://github.com/libsdl-org/SDL/releases/download/release-$VERSION/SDL2-$VERSION.tar.gz
PREFIX=${1:-/usr/local}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
echo "== SDL2 $VERSION: download"
curl -sSfL --retry 3 -o "$work/sdl.tar.gz" "$URL"
echo "$SHA256  $work/sdl.tar.gz" | sha256sum -c -
tar -xzf "$work/sdl.tar.gz" -C "$work"
echo "== SDL2 $VERSION: build"
cmake -S "$work/SDL2-$VERSION" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$PREFIX" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF
cmake --build "$work/build"
echo "== SDL2 $VERSION: install into $PREFIX"
cmake --install "$work/build"
if [ "$(id -u)" = 0 ] && command -v ldconfig >/dev/null; then
  ldconfig
fi
echo "SDL2 $VERSION installed in $PREFIX"
