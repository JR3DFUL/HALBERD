#!/bin/sh
# Builds the mod into build/<name>.nrm (docs/modder/setup.md). Needs clang and lld with the MIPS
# target, and RecompModTool (RECOMP_MOD_TOOL, or on the PATH), which comes
# with N64Recomp: cmake --build <build> --target RecompModTool.
set -e
cd "$(dirname "$0")"
mkdir -p build
clang -target mips -mips2 -mabi=32 -O2 -G0 -mno-abicalls -mno-odd-spreg -mno-check-zero-division -fomit-frame-pointer \
  -ffreestanding -fno-builtin -ffunction-sections -ffp-contract=off -Wall -I ../../recomp/mod-api -c mod.c -o build/mod.o
ld.lld -T mod.ld --emit-relocs --unresolved-symbols=ignore-all -nostdlib -e 0 build/mod.o -o build/mod.elf
"${RECOMP_MOD_TOOL:-RecompModTool}" mod.toml build
echo "Copy the .nrm in build/ to HALBERD's mods folder (Esc > Add-Ons > Mods > Mods Folder) and restart."
