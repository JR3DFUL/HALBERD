#!/usr/bin/env bash
# Fetch halberd-recomp's dependencies at the pinned commits.
#
#   recomp/deps.sh [DEPS_DIR]        (default: <repo>/third_party)
#
# Clones (or re-pins) N64Recomp, N64ModernRuntime and rt64 with all their
# submodules. third_party/ is gitignored; recomp/CMakeLists.txt finds the
# clones there (or wherever -DHALBERD_DEPS_DIR points).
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

mkdir -p "$DEPS"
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
