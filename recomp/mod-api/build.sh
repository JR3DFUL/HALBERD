#!/bin/sh
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds the code of a mod in recomp/mods from its src/ (mod.c, mod.toml), or
# of all of them:
#   mod-api/build.sh kirby-colors
# What it makes is in the repository, so building HALBERD needs none of this.
# Needs clang and lld with the MIPS target, and RecompModTool
# (RECOMP_MOD_TOOL, or on the PATH), which comes with N64Recomp:
# cmake --build <build> --target RecompModTool.
set -e
api=$(cd "$(dirname "$0")" && pwd)
mods=$(cd "$api/../mods" && pwd)
[ $# -gt 0 ] || set -- $(cd "$mods" && for d in */src/mod.toml; do echo "${d%%/*}"; done)
for mod; do
  cd "$mods/$mod/src"
  mkdir -p build
  clang -target mips -mips2 -mabi=32 -O2 -G0 -mno-abicalls -mno-odd-spreg -mno-check-zero-division -fomit-frame-pointer \
    -ffreestanding -fno-builtin -ffunction-sections -ffp-contract=off -Wall -I "$api" -c mod.c -o build/mod.o
  ld.lld -T "$api/mod.ld" --emit-relocs --unresolved-symbols=ignore-all -nostdlib -e 0 build/mod.o -o build/mod.elf
  "${RECOMP_MOD_TOOL:-RecompModTool}" mod.toml build
  cp build/mod.json build/mod_syms.bin build/mod_binary.bin ..
  echo "$mod: built"
done
