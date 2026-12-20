#!/usr/bin/env bash
# Fetch halberd-recomp's dependencies at the pinned commits.
#
#   recomp/deps.sh [DEPS_DIR]        (default: <repo>/third_party)
#
# Clones (or re-pins) N64Recomp, N64ModernRuntime, rt64 and
# RecompAchievements with all their submodules, and fetches xBRZ's three files
# and librashader's C header and licence. third_party/ is gitignored;
# recomp/CMakeLists.txt finds the clones there (or wherever
# -DHALBERD_DEPS_DIR points). The librashader library itself is
# recomp/tools/librashader.sh's.
#
# Runs on Linux, macOS, and Windows from Git Bash (Git for Windows).
#
# These projects are used as pinned, UNMODIFIED dependencies. Do not patch
# them in place, and do not report HALBERD problems to them (see
# recomp/README.md).
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEPS=${1:-$ROOT/third_party}

# name url sha -- keep in sync with recomp/README.md "Dependencies".
PINS=(
  "N64Recomp https://github.com/N64Recomp/N64Recomp 598ce2080004a5672d604dceadbda436045307b7"
  "N64ModernRuntime https://github.com/N64Recomp/N64ModernRuntime e4342ae030a9d94aa97a81aafd3368ed7daa74df"
  "rt64 https://github.com/rt64/rt64 d9817c68ffd7328cd0af383af124971489366e18"
  "RecompAchievements https://github.com/elripalda/RecompAchievements 3b95f14d195a56e24cc12608d52b408398bd561a"
)

# Git for Windows: some files in rt64's submodules (spirv-cross test
# references) come close to Windows' 260-character path limit. Allow long
# paths for every git command run here, without touching the user's config.
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*)
    n=${GIT_CONFIG_COUNT:-0}
    export "GIT_CONFIG_KEY_$n=core.longpaths" "GIT_CONFIG_VALUE_$n=true" "GIT_CONFIG_COUNT=$((n + 1))"
    ;;
esac

# Single files, fetched at a pinned commit and checked:
# xBRZ (GPL-3.0) as PPSSPP carries it (texture upscaling).
XBRZ_URL=https://raw.githubusercontent.com/hrydgard/ppsspp/cff8ff8fc30f6402ce731dc8cd92848865925974/ext/xbrz
XBRZ_FILES=(
  "xbrz.h f0c59293edf8268abe7e749f017fe84c9ae38303aef2afc3244b2fdba9aeb69c"
  "xbrz.cpp 35283301d48ff518c8394c674195d086325697a51bf4d72213e636f1df213c7e"
  "config.h bbb7d3ab1c25851673a71c126188cc1f02dc483819f04af8a8241dac71e9fe1a"
)

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
  else shasum -a 256 "$1" | cut -d' ' -f1; fi
}

mkdir -p "$DEPS"
mkdir -p "$DEPS/xbrz"
for entry in "${XBRZ_FILES[@]}"; do
  read -r file sum <<<"$entry"
  dst=$DEPS/xbrz/$file
  if [ ! -f "$dst" ] || [ "$(sha256 "$dst")" != "$sum" ]; then
    echo "== fetch xbrz/$file"
    curl -fsSL -o "$dst.part" "$XBRZ_URL/$file"
    if [ "$(sha256 "$dst.part")" != "$sum" ]; then
      rm -f "$dst.part"
      echo "error: xbrz/$file does not match its pinned checksum" >&2
      exit 1
    fi
    mv "$dst.part" "$dst"
  fi
done
echo "xbrz ppsspp@cff8ff8"

# librashader's C header (MIT) at its 0.12.0 release, and its licence
# (MPL-2.0, shipped with the library); keep in sync with
# recomp/tools/librashader.sh.
LIBRASHADER_URL=https://raw.githubusercontent.com/SnowflakePowered/librashader/87e8a97b50516d997defeaa168173dcd185d4022
LIBRASHADER_FILES=(
  "include/librashader.h 5d478897c391af3f60015810b67785ae1a286d262a845485276e36ded9f21e62"
  "LICENSE.md 69c15395f33bc9ce8e1d8b6cef42b7e49cdec4c6f5233d4b9cfc4bfa335f97f9"
)
mkdir -p "$DEPS/librashader/include"
for entry in "${LIBRASHADER_FILES[@]}"; do
  read -r file sum <<<"$entry"
  dst=$DEPS/librashader/$file
  if [ ! -f "$dst" ] || [ "$(sha256 "$dst")" != "$sum" ]; then
    echo "== fetch librashader/$file"
    curl -fsSL -o "$dst.part" "$LIBRASHADER_URL/$file"
    if [ "$(sha256 "$dst.part")" != "$sum" ]; then
      rm -f "$dst.part"
      echo "error: librashader/$file does not match its pinned checksum" >&2
      exit 1
    fi
    mv "$dst.part" "$dst"
  fi
done
echo "librashader header 0.12.0"

for pin in "${PINS[@]}"; do
  read -r name url sha <<<"$pin"
  dir=$DEPS/$name
  if [ ! -d "$dir/.git" ]; then
    echo "== clone $name"
    git clone -q "$url" "$dir"
  fi
  if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" != "$sha" ]; then
    if ! git -C "$dir" rev-parse -q --verify "$sha^{commit}" >/dev/null 2>&1; then
      git -C "$dir" fetch -q origin "$sha" || git -C "$dir" fetch -q origin
    fi
    echo "== pin $name at $sha"
    git -C "$dir" checkout -q --detach "$sha"
  fi
  if [ -n "$(git -C "$dir" status --porcelain --untracked-files=no)" ]; then
    echo "warning: $dir has local modifications; HALBERD expects it unmodified" >&2
  fi
  git -C "$dir" submodule update -q --init --recursive
  echo "$name $(git -C "$dir" rev-parse --short HEAD)"
done
