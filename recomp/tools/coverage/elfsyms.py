# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal reader for the symbol table of the decomp's 32-bit big-endian
MIPS ELF (no dependencies). Used to turn decomp symbol names in coverage
scripts into N64 addresses."""

import struct


def read_symbols(path):
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 2:
        raise ValueError("%s: not a 32-bit big-endian ELF" % path)
    e_shoff, = struct.unpack_from(">I", data, 0x20)
    e_shentsize, e_shnum, _ = struct.unpack_from(">HHH", data, 0x2E)
    sections = []
    for i in range(e_shnum):
        sections.append(struct.unpack_from(">IIIIIIIIII", data, e_shoff + i * e_shentsize))
    syms = {}
    for sh in sections:
        if sh[1] != 2:  # SHT_SYMTAB
            continue
        strtab = sections[sh[6]]
        str_off = strtab[4]
        off, size, entsize = sh[4], sh[5], sh[9]
        for j in range(size // entsize):
            st_name, st_value, st_size, st_info, _, st_shndx = struct.unpack_from(">IIIBBH", data, off + j * entsize)
            if st_name == 0 or st_shndx == 0:
                continue
            end = data.index(b"\0", str_off + st_name)
            name = data[str_off + st_name:end].decode("ascii", "replace")
            # first definition wins; ignore splat's ".NON_MATCHING" aliases
            if "." not in name and name not in syms:
                syms[name] = st_value
    return syms
