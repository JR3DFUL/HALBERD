# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Symbol names -> N64 addresses, and bytes at an N64 address, from HALBERD's
committed symbol files (recomp/symbols/) and the ROM. No dependencies.
Used to turn symbol names in coverage scripts into addresses."""

import os
import re

_SECTION = re.compile(r'^\[\[section\]\]\s*\nname = "([^"]+)"\s*\n(?:rom = (0x[0-9A-Fa-f]+)\s*\n)?'
                      r'vram = (0x[0-9A-Fa-f]+)\s*\nsize = (0x[0-9A-Fa-f]+)', re.M)
_NAME = re.compile(r'\{ name = "([^"]+)", vram = (0x[0-9A-Fa-f]+)')


def load(sym_dir):
    """(symbols, sections): {name: vram} over functions and data (first
    definition wins; names with a '.' skipped), and [(name, rom, vram, size)]
    of the sections that are in the ROM, in file order."""
    syms, sections, seen = {}, [], set()
    for fname in ("kirby.us.syms.toml", "kirby.us.data.syms.toml"):
        with open(os.path.join(sym_dir, fname), encoding="utf-8") as fh:
            text = fh.read()
        for m in _SECTION.finditer(text):
            if m.group(2) is not None and m.group(1) not in seen:
                seen.add(m.group(1))
                sections.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), int(m.group(4), 16)))
        for m in _NAME.finditer(text):
            name = m.group(1)
            if "." not in name and name not in syms:
                syms[name] = int(m.group(2), 16)
    return syms, sections


def read_bytes(rom, sections, addr, size):
    """`size` bytes at N64 address `addr`, from the ROM (.z64 bytes) through
    the first section whose VRAM range holds them."""
    for _, rom_off, vram, sec_size in sections:
        if vram <= addr and addr + size <= vram + sec_size:
            off = rom_off + addr - vram
            return rom[off:off + size]
    raise KeyError("0x%08X is not in a ROM section" % addr)
