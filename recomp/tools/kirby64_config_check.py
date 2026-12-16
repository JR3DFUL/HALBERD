#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Derive the ELF-dependent parts of recomp/kirby64.toml, or check them.

1. function_sizes: size the zero-size function symbols N64Recomp would
   otherwise mis-handle.

N64Recomp (ELF input mode) only recompiles STT_FUNC symbols with a nonzero
st_size. A few local functions in our decomp's ELF -- statics of the
IDO-compiled audio TUs (audio.c, the -O3 libn_audio objects) -- carry size 0.
Calls to them become N64Recomp "static_<sec>_<addr>" functions whose length is
"up to the next symbol", and the next symbol is the zero-size symbol itself,
so the static comes out EMPTY (it just returns). That silently breaks audio.

This script reads the linked ELF and prints, for every zero-size STT_FUNC
symbol inside a code segment's .text range, the size from its address to the
next function start (any FUNC symbol, sized or not, or the end of .text),
with trailing zero words (alignment nops) trimmed. Output is TOML for
[input].function_sizes in recomp/kirby64.toml.

2. The overlay table in the dma_overlay_load hook: { ROM start, ROM end,
   VRAM } of every .ovlN section, in N order. It must equal the ELF's.

  --check FILE.toml   exit 1 unless FILE.toml's function_sizes and overlay
                      table match the ELF (the generator runs this).
"""
import os
import re
import struct
import subprocess
import sys

READELF = 'mips-linux-gnu-readelf'


def read_elf(path):
    sections = {}
    out = subprocess.check_output([READELF, '-S', '-W', path]).decode()
    for m in re.finditer(r'\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)', out):
        sections[int(m.group(1))] = dict(name=m.group(2), addr=int(m.group(4), 16),
                                         off=int(m.group(5), 16), size=int(m.group(6), 16))
    syms = []
    for line in subprocess.check_output([READELF, '-s', '-W', path]).decode().splitlines():
        p = line.split()
        if len(p) < 8 or not p[0].endswith(':') or p[1] == 'Value':
            continue
        size = int(p[2], 16) if p[2].startswith('0x') else int(p[2])
        syms.append(dict(value=int(p[1], 16), size=size, type=p[3], bind=p[4], ndx=p[6], name=p[7]))
    return sections, syms


def compute(path):
    sections, syms = read_elf(path)
    data = open(path, 'rb').read()
    bounds = {}
    for s in syms:
        m = re.match(r'^(main|ovl\d+)_(TEXT_START|TEXT_END)$', s['name'])
        if m:
            bounds.setdefault(m.group(1), {})[m.group(2)] = s['value']
    by_name = {v['name']: k for k, v in sections.items()}
    result = []
    for seg, b in bounds.items():
        idx = by_name.get('.' + seg)
        if idx is None:
            continue
        sec = sections[idx]
        ts, te = b['TEXT_START'], b['TEXT_END']
        funcs = [s for s in syms if s['type'] == 'FUNC' and s['ndx'] == str(idx) and ts <= s['value'] < te]
        starts = sorted(set(s['value'] for s in funcs) | {te})
        for s in funcs:
            if s['size'] != 0 or s['name'].startswith('.'):
                continue  # sized, or a jump-table label exported as FUNC
            if any(o['value'] == s['value'] and o['size'] > 0 for o in funcs):
                continue  # alias of a sized function
            end = next(a for a in starts if a > s['value'])
            off = sec['off'] + (s['value'] - sec['addr'])
            words = list(struct.unpack('>%dI' % ((end - s['value']) // 4), data[off:off + end - s['value']]))
            while len(words) > 2 and words[-1] == 0 and words[-2] == 0:
                words.pop()  # keep the delay slot after jr $ra, drop padding
            result.append((s['value'], s['name'], len(words) * 4))
    return sorted(result)


def overlay_table(path):
    sections, syms = read_elf(path)
    rom = {}
    for s in syms:
        m = re.match(r'^(ovl\d+)_ROM_(START|END)$', s['name'])
        if m:
            rom.setdefault(m.group(1), {})[m.group(2)] = s['value']
    rows = []
    for idx, sec in sections.items():
        m = re.match(r'^\.ovl(\d+)$', sec['name'])
        if m:
            seg = 'ovl' + m.group(1)
            rows.append((int(m.group(1)), rom[seg]['START'], rom[seg]['END'], sec['addr']))
            assert rom[seg]['END'] - rom[seg]['START'] == sec['size'], seg
    return [r[1:] for r in sorted(rows)]


def render_overlays(rows):
    return ', '.join('{0x%06X, 0x%06X, 0x%08X}' % r for r in rows)


def main():
    elf = sys.argv[1]
    entries = compute(elf)
    ovls = overlay_table(elf)
    if len(sys.argv) > 3 and sys.argv[2] == '--check':
        text = open(sys.argv[3]).read()
        # The overlay table of the dma_overlay_load hook (src/game_code.cpp).
        code_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'src', 'game_code.cpp')
        code = open(code_path).read()
        m = re.search(r'kOverlays\[\]\[3\] = \{(.*?)\};', code, re.S)
        have_ovls = [tuple(int(x, 16) for x in t) for t in
                     re.findall(r'\{(0x[0-9A-Fa-f]+), (0x[0-9A-Fa-f]+), (0x[0-9A-Fa-f]+)\}', m.group(1))] if m else []
        if have_ovls != ovls:
            sys.stderr.write('The overlay table (kOverlays) in %s does not match the ELF. It must hold:\n' % code_path)
            sys.stderr.write('%s\n' % render_overlays(ovls))
            sys.exit(1)
        have = set(re.findall(r'\{\s*name\s*=\s*"([^"]+)"\s*,\s*size\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*\}', text))
        have = {(n, int(v, 0)) for n, v in have}
        want = {(n, sz) for _, n, sz in entries}
        if have != want:
            sys.stderr.write('function_sizes in %s is out of date with the ELF.\n' % sys.argv[3])
            sys.stderr.write('  missing: %s\n  stale:   %s\n' % (sorted(want - have), sorted(have - want)))
            sys.stderr.write('Replace the block with:\n')
            sys.stderr.write(render(entries))
            sys.exit(1)
        return
    sys.stdout.write(render(entries))
    sys.stdout.write('\n# overlay table for the dma_overlay_load hook (kOverlays, src/game_code.cpp):\n')
    sys.stdout.write('# %s\n' % render_overlays(ovls))


def render(entries):
    lines = ['function_sizes = [']
    for addr, name, size in entries:
        lines.append('    { name = "%s", size = 0x%X },  # 0x%08X' % (name, size, addr))
    lines.append(']')
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    main()
