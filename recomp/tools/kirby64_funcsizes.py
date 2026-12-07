#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Size the zero-size function symbols N64Recomp would otherwise mis-handle.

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

  --check FILE.toml   exit 1 unless FILE.toml's function_sizes lists exactly
                      these names with these sizes (the generator runs this).
"""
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


def main():
    elf = sys.argv[1]
    entries = compute(elf)
    if len(sys.argv) > 3 and sys.argv[2] == '--check':
        text = open(sys.argv[3]).read()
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


def render(entries):
    lines = ['function_sizes = [']
    for addr, name, size in entries:
        lines.append('    { name = "%s", size = 0x%X },  # 0x%08X' % (name, size, addr))
    lines.append(']')
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    main()
