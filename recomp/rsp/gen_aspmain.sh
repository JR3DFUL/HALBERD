#!/usr/bin/env bash
# Recompile Kirby 64's audio microcode (n_aspMain) with RSPRecomp.
#
#   recomp/rsp/gen_aspmain.sh /path/to/baserom.us.z64 [RSPRecomp binary]
#
# Writes recomp/rsp/generated/aspMain.cpp (gitignored); reconfigure/rebuild
# halberd-recomp afterwards and the audio tasks run it instead of completing
# silently. RSPRecomp comes from the pinned N64Recomp clone
# (third_party/N64Recomp/build/RSPRecomp; built here if missing).
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
ROM=${1:?usage: gen_aspmain.sh ROM [RSPRecomp]}
RSPRECOMP=${2:-$ROOT/third_party/N64Recomp/build/RSPRecomp}
SHA=6cea2d46b929a3bb347b060a77fccc83526fb855

ROM=$(readlink -f "$ROM")
got=$(sha1sum "$ROM" | cut -c1-40)
[ "$got" = "$SHA" ] || { echo "gen_aspmain: $ROM sha1 $got != $SHA (need the US .z64 dump)" >&2; exit 1; }

if [ ! -x "$RSPRECOMP" ]; then
  N64R=$ROOT/third_party/N64Recomp
  [ -f "$N64R/CMakeLists.txt" ] || { echo "gen_aspmain: no $N64R (run recomp/deps.sh)" >&2; exit 1; }
  cmake -S "$N64R" -B "$N64R/build" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
  ninja -C "$N64R/build" RSPRecomp >/dev/null
  RSPRECOMP=$N64R/build/RSPRecomp
fi

mkdir -p "$HERE/generated"
python3 -I - "$HERE/aspMain.toml" "$ROM" "$HERE/generated/aspMain.toml" <<'EOF'
import re, struct, sys
cfg_path, rom_path, out_path = sys.argv[1:4]
cfg = open(cfg_path, encoding="utf-8").read()
rom = open(rom_path, "rb").read()

def num(key):
    return int(re.search(r"^%s\s*=\s*(0x[0-9A-Fa-f]+|\d+)" % key, cfg, re.M).group(1), 0)

text_off, text_size, text_addr = num("text_offset"), num("text_size"), num("text_address")
listed = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+",
          re.search(r"extra_indirect_branch_targets\s*=\s*\[(.*?)\]", cfg, re.S).group(1))]

# The jump table: 16 halfwords at the start of the ucode data (ROM 0x42940).
# The RSP PC is 12 bits, so each entry runs at (entry | 0x1000); entries
# that land below the text (0 -> 0x1000) are unused commands.
lo, hi = text_addr & 0xFFFF, (text_addr & 0xFFFF) + text_size
table = struct.unpack(">16H", rom[0x42940:0x42940 + 32])
found = [t | 0x1000 for t in table if lo <= (t | 0x1000) < hi and t % 4 == 0]
if found != listed:
    sys.exit("gen_aspmain: jump table in ROM %s != aspMain.toml %s"
             % ([hex(x) for x in found], [hex(x) for x in listed]))
first = struct.unpack(">I", rom[text_off:text_off + 4])[0]
print("gen_aspmain: text ROM 0x%X size 0x%X at 0x%08X, first word %08X, %d jump targets OK"
      % (text_off, text_size, text_addr, first, len(found)))

cfg = re.sub(r'^rom_file_path\s*=.*$', 'rom_file_path = "%s"' % rom_path, cfg, flags=re.M)
cfg = re.sub(r'^output_file_path\s*=.*$', 'output_file_path = "aspMain.cpp"', cfg, flags=re.M)
open(out_path, "w", encoding="utf-8").write(cfg)
EOF

"$RSPRECOMP" "$HERE/generated/aspMain.toml"
echo "gen_aspmain: wrote $HERE/generated/aspMain.cpp ($(wc -l < "$HERE/generated/aspMain.cpp") lines)"
