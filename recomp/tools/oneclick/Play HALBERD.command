#!/usr/bin/env bash
# HALBERD one-click for macOS (Apple silicon): double-click this file. If
# macOS refuses the first time, right-click it > Open.
#
# The first time it installs what building needs (Homebrew's cmake, ninja
# and sdl2; it asks before installing Homebrew itself), builds HALBERD and
# starts it; after that it just starts it, and rebuilds by itself when the
# branch changed. Xcode itself (free, App Store) must be installed: Apple
# does not allow installing it from a script. No game files are involved:
# HALBERD asks for your ROM when it starts.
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
stop() { printf '\nHALBERD could not be set up: %s\n' "$*" >&2; read -r -p "Press Enter to close. " _ || true; exit 1; }

say "Checking what building HALBERD needs"
if ! xcrun -sdk macosx metal --version >/dev/null 2>&1; then
  if [ -d /Applications/Xcode.app ]; then
    say "Downloading Xcode's Metal compiler"
    xcodebuild -downloadComponent MetalToolchain || stop "Xcode's Metal compiler did not install."
  else
    open "macappstore://apps.apple.com/app/xcode/id497799835" || true
    stop "Xcode is needed (free, App Store; the page is open now). Install it, open it once, then double-click this file again."
  fi
fi
if ! command -v brew >/dev/null; then
  for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
fi
if ! command -v brew >/dev/null; then
  say "Homebrew (https://brew.sh) is needed for cmake, ninja and SDL2."
  read -r -p "Press Enter to install Homebrew (it asks for your password), or close this window to stop. " _
  /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)" || stop "Homebrew did not install."
  eval "$(/opt/homebrew/bin/brew shellenv)"
fi
brew install cmake ninja sdl2 || stop "brew could not install cmake, ninja and sdl2."

say "Building HALBERD (the first time takes a while)"
recomp/build.sh || stop "the build failed (see above)."
printf '%s\n' "$head" > "$STAMP"

say "Starting HALBERD"
exec "$EXE" "$@"
