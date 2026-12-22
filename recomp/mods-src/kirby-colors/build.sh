#!/bin/sh
# Builds the mod and puts it in recomp/mods. Needs clang and lld with the MIPS
# target, and RecompModTool (RECOMP_MOD_TOOL, or on the PATH), which comes
# with N64Recomp: cmake --build <build> --target RecompModTool. What it
# makes is in the repository, so building HALBERD needs none of it.
set -e
cd "$(dirname "$0")"
mkdir -p build
clang -target mips -mips2 -mabi=32 -O2 -G0 -mno-abicalls -mno-odd-spreg -fomit-frame-pointer \
  -ffreestanding -fno-builtin -ffunction-sections -Wall -c mod.c -o build/mod.o
ld.lld -T mod.ld --emit-relocs --unresolved-symbols=ignore-all -nostdlib -e 0 build/mod.o -o build/mod.elf
"${RECOMP_MOD_TOOL:-RecompModTool}" mod.toml build
cp build/mod.json build/mod_syms.bin build/mod_binary.bin ../../mods/kirby-colors/
