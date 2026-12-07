#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise N64Recomp output for Kirby 64 and fail on anything unexpected.

  kirby64_recomp_report.py RECOMPILED_FUNCS_DIR GEN_DIR

Prints functions emitted per section, N64Recomp-created static functions,
jal targets left to runtime lookup, and the external *_recomp functions the
generated code calls (the runtime must provide every one of them; the list is
also written to GEN_DIR/runtime_funcs_required.txt). Exits 1 if N64Recomp
reported an error line or an empty static function was emitted.
"""
import glob
import os
import re
import sys

out_dir, gen_dir = sys.argv[1], sys.argv[2]

defined = set()
called = set()
empty_funcs = []
lookups = 0
func_re = re.compile(r'^RECOMP_FUNC void (\w+)\(uint8_t\* rdram, recomp_context\* ctx\) \{')
call_re = re.compile(r'\b(\w+)\(rdram, ctx\);')
for path in sorted(glob.glob(os.path.join(out_dir, 'funcs*.c'))):
    cur = None
    body = 0
    with open(path) as f:
        for line in f:
            m = func_re.match(line)
            if m:
                if cur is not None and body == 0:
                    empty_funcs.append(cur)
                cur = m.group(1)
                body = 0
                defined.add(cur)
                continue
            if cur is not None and line.lstrip().startswith('// 0x'):
                body += 1
            lookups += line.count('LOOKUP_FUNC(')
            for c in call_re.findall(line):
                called.add(c)
    if cur is not None and body == 0:
        empty_funcs.append(cur)

# Section table.
inl = open(os.path.join(out_dir, 'recomp_overlays.inl')).read()
sections = []
for m in re.finditer(r'static FuncEntry section_(\d+)_(\w+?)_funcs\[\] = \{\n(.*?)\};', inl, re.S):
    sections.append((m.group(2), m.group(3).count('.func =')))

statics = sorted(n for n in defined if n.startswith('static_'))
external = sorted(c for c in called - defined)

err_path = os.path.join(gen_dir, 'n64recomp.err')
err_lines = open(err_path).read().splitlines() if os.path.exists(err_path) else []
ambiguous = [l for l in err_lines if 'Ambiguous jal target' in l]
other_err = [l for l in err_lines if l.strip() and 'Ambiguous jal target' not in l]

print('== N64Recomp output summary')
print('functions emitted (RECOMP_FUNC bodies): %d' % len(defined))
print('section table entries: %d sections, %d function entries' %
      (len(sections), sum(n for _, n in sections)))
for name, n in sections:
    print('  %-8s %5d' % (name, n))
print('N64Recomp static functions (callable by jal only, not by pointer): %d %s' % (len(statics), ' '.join(statics)))
print('jal targets resolved at runtime via LOOKUP_FUNC: %d' % len(ambiguous))
for l in ambiguous:
    print('  ' + l)
print('LOOKUP_FUNC sites in total (jalr + the above): %d' % lookups)
print('external functions the runtime must provide: %d' % len(external))
print('  ' + ' '.join(external))
with open(os.path.join(gen_dir, 'runtime_funcs_required.txt'), 'w') as f:
    f.write('\n'.join(external) + '\n')

bad = False
if empty_funcs:
    stubs = [n for n in empty_funcs if not n.startswith('static_')]
    statics_empty = [n for n in empty_funcs if n.startswith('static_')]
    print('stubbed (empty) functions: %d %s' % (len(stubs), ' '.join(stubs)))
    if statics_empty:
        print('ERROR: empty static functions (a zero-size symbol without function_sizes?): ' + ' '.join(statics_empty))
        bad = True
if other_err:
    print('ERROR: N64Recomp stderr:')
    for l in other_err[:40]:
        print('  ' + l)
    bad = True
sys.exit(1 if bad else 0)
