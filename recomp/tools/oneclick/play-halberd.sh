#!/usr/bin/env bash
# HALBERD one-click for Linux: run this file (double-click "Run" in a file
# manager, or recomp/tools/oneclick/play-halberd.sh).
#
# The first time it installs what building needs (Debian/Ubuntu: apt, which
# asks for your password; Fedora: dnf; Arch: pacman), builds HALBERD and
# starts it; after that it just starts it, and rebuilds by itself when the
# branch changed. Arguments go to the program (e.g. a ROM path). No game
# files are involved: HALBERD asks for your ROM when it starts.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../.."
EXE=recomp/build/halberd-recomp
STAMP=recomp/build/oneclick-built-from.txt
head=$(git rev-parse HEAD 2>/dev/null || true)

if [ -x "$EXE" ] && { [ -z "$head" ] || [ "$(cat "$STAMP" 2>/dev/null)" = "$head" ]; }; then
  exec "$EXE" "$@"
fi

say() { printf '\n== %s\n' "$*"; }
sudo_() { if [ "$(id -u)" -eq 0 ]; then "$@"; else sudo "$@"; fi; }

say "Checking what building HALBERD needs"
if command -v apt-get >/dev/null; then
  pkgs=(cmake ninja-build clang lld python3 git curl libsdl2-dev libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev)
  missing=()
  for p in "${pkgs[@]}"; do dpkg -s "$p" >/dev/null 2>&1 || missing+=("$p"); done
  if [ ${#missing[@]} -gt 0 ]; then
    say "Installing: ${missing[*]}"
    sudo_ apt-get install -y "${missing[@]}" || { sudo_ apt-get update && sudo_ apt-get install -y "${missing[@]}"; }
  fi
elif command -v dnf >/dev/null; then
  sudo_ dnf install -y cmake ninja-build clang lld python3 git curl SDL2-devel vulkan-loader-devel gtk3-devel libX11-devel libXrandr-devel
elif command -v pacman >/dev/null; then
  sudo_ pacman -S --needed --noconfirm cmake ninja clang lld python git curl sdl2 vulkan-icd-loader vulkan-headers gtk3 libx11 libxrandr
else
  echo "Install these with your package manager, then run this again:" >&2
  echo "  cmake ninja clang lld python3 git curl, and the SDL2, Vulkan, GTK3, X11 and Xrandr development files" >&2
  exit 1
fi

say "Building HALBERD (the first time takes a while)"
recomp/build.sh
printf '%s\n' "$head" > "$STAMP"

say "Starting HALBERD"
exec "$EXE" "$@"
