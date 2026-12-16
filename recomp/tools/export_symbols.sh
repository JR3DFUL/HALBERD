#!/usr/bin/env bash
# MAINTAINERS ONLY. Re-export recomp/symbols/ from our Kirby 64 decomp.
# Building or running HALBERD never needs this: the program recompiles the
# game from the player's ROM with the committed symbol file.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   recomp/tools/export_symbols.sh [--build-decomp]
#
# Run it when the decomp names or splits functions differently and HALBERD
# should follow. The decomp checkout is READ ONLY to this script: it reads
# the decomp's finished build (objects, linker script, ROM) and writes
# nothing there. Its scratch output goes to recomp/gen/ (gitignored).
#
# Steps:
#   1. check the decomp's build exists and its ROM is byte-exact (with
#      --build-decomp only: first build it -- the one mode that writes into
#      the decomp checkout, so it is never the default)
#   2. repeat the decomp's own final link (taken from `make -n`, a dry run)
#      with --emit-relocs, writing recomp/gen/kirby.us.elf and .map
#   3. check manual_funcs/function_sizes in recomp/kirby64.toml and the
#      overlay table in recomp/src/game_code.cpp against that ELF
#   4. run N64Recomp (unmodified) on the ELF with --dump-context and write
#      recomp/symbols/kirby.us.syms.toml (sections, functions) and
#      recomp/symbols/kirby.us.data.syms.toml (data symbols, for tools)
#
# Then rebuild, run the game (the coverage harness), and commit
# recomp/symbols/.
#
# Environment:
#   KIRBY64_DECOMP   decomp checkout (default: <HALBERD>/../kirby64_decomp)
#   N64RECOMP        N64Recomp binary (default: third_party/N64Recomp/build/N64Recomp)
#   JOBS             make -j for the decomp build (default: nproc)
#
# The symbol files hold names, addresses and sizes only -- no code or data.
# The ELF and anything generated from the ROM must never be committed.

set -euo pipefail

EXPECTED_SHA1=6cea2d46b929a3bb347b060a77fccc83526fb855

RECOMP_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
HALBERD_DIR="$(CDPATH= cd -- "$RECOMP_DIR/.." && pwd)"
DECOMP="${KIRBY64_DECOMP:-$HALBERD_DIR/../kirby64_decomp}"
N64RECOMP="${N64RECOMP:-$HALBERD_DIR/third_party/N64Recomp/build/N64Recomp}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
GEN_DIR="$RECOMP_DIR/gen"
SYM_DIR="$RECOMP_DIR/symbols"
CONFIG="$RECOMP_DIR/kirby64.toml"

BUILD=0
for arg in "$@"; do
    case "$arg" in
        --build-decomp) BUILD=1 ;;
        --no-build) BUILD=0 ;;  # the default; accepted for old command lines
        -h|--help) sed -n '2,36p' "$0"; exit 0 ;;
        *) echo "generate.sh: unknown argument $arg" >&2; exit 2 ;;
    esac
done

die() { echo "generate.sh: $*" >&2; exit 1; }

[ -d "$DECOMP" ] || die "decomp not found at $DECOMP (set KIRBY64_DECOMP)"
DECOMP="$(CDPATH= cd -- "$DECOMP" && pwd)"
[ -x "$N64RECOMP" ] || die "N64Recomp not built at $N64RECOMP (set N64RECOMP)"
command -v mips-linux-gnu-ld >/dev/null || die "mips-linux-gnu binutils not installed"

# ---------------------------------------------------------------- 1. decomp
if [ "$BUILD" = 1 ]; then
    [ -f "$DECOMP/baserom.us.z64" ] || die "$DECOMP/baserom.us.z64 is missing"
    (
        cd "$DECOMP"
        if [ ! -d assets/geo ]; then
            echo "== extracting assets"
            tools/extract_assets baserom.us.z64
        fi
        if [ ! -f kirby.ld ]; then
            echo "== splat"
            uv run splat split kirby64.yaml
        fi
        echo "== building the decomp"
        bash tools/decomp/mk.sh "-j$JOBS"
    )
fi

[ -f "$DECOMP/build/kirby.us.z64" ] || die "no $DECOMP/build/kirby.us.z64: build the decomp first (in the decomp checkout), or pass --build-decomp"
rom_sha1="$(sha1sum "$DECOMP/build/kirby.us.z64" | cut -c1-40)"
[ "$rom_sha1" = "$EXPECTED_SHA1" ] || die "decomp ROM sha1 is $rom_sha1, expected $EXPECTED_SHA1"
echo "== decomp ROM matches ($rom_sha1)"

# ---------------------------------------------------------------- 2. link
# Ask make for the decomp's exact final link command (dry run, linker script
# treated as changed so the rule fires), then redirect its outputs and keep
# relocations. Taking the command from make keeps this in step with any
# change to the decomp's LDFLAGS or library list.
link_cmd="$(cd "$DECOMP" && make -s -n -W build/kirby.ld build/kirby.us.elf 2>/dev/null \
            | grep -E '^[^ ]*ld .* -o build/kirby\.us\.elf( |$)' || true)"
[ "$(printf '%s\n' "$link_cmd" | grep -c .)" = 1 ] \
    || die "could not find exactly one link command in 'make -n' output of the decomp"
case "$link_cmd" in *"-Map build/kirby.us.map"*) ;; *) die "unexpected link command: $link_cmd" ;; esac
# The link runs in the decomp directory (its linker scripts and -L paths are
# relative) but its only outputs are absolute paths under recomp/gen/.
mkdir -p "$GEN_DIR"
gen_q="$(printf '%q' "$GEN_DIR")"
link_cmd="${link_cmd/-Map build\/kirby.us.map/-Map $gen_q/kirby.us.map}"
link_cmd="${link_cmd/-o build\/kirby.us.elf/--emit-relocs -o $gen_q/kirby.us.elf}"
echo "== linking with relocations: $link_cmd"
(cd "$DECOMP" && eval "$link_cmd")

# The relocation-keeping link must load exactly the bytes of the real one.
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
mips-linux-gnu-objcopy "$DECOMP/build/kirby.us.elf" "$tmp/a.bin" -O binary
mips-linux-gnu-objcopy "$GEN_DIR/kirby.us.elf" "$tmp/b.bin" -O binary
cmp -s "$tmp/a.bin" "$tmp/b.bin" || die "relocation link differs from the ROM link"


# ---------------------------------------------------------------- 3. config
python3 "$RECOMP_DIR/tools/kirby64_config_check.py" "$GEN_DIR/kirby.us.elf" --check "$CONFIG"

# ---------------------------------------------------------------- 4. symbols
# kirby64.toml in ELF input mode: the ELF in place of the symbol file and the
# ROM. Absolute paths, so the config can live in gen/.
elf_cfg="$GEN_DIR/kirby64.elf-input.toml"
python3 - "$CONFIG" "$GEN_DIR" "$elf_cfg" <<'PYEOF'
import re, sys
cfg, gen, out = sys.argv[1:4]
s = open(cfg, encoding="utf-8").read()
def sub(key, line):
    global s
    s, n = re.subn(r'^%s\s*=.*$' % key, line.replace('\\', '/'), s, count=1, flags=re.M)
    if n != 1:
        sys.exit("export_symbols: no %s line in %s" % (key, cfg))
sub("symbols_file_path", 'elf_path = "%s/kirby.us.elf"' % gen)
sub("rom_file_path", "")
sub("output_func_path", 'output_func_path = "%s/unused"' % gen)
open(out, "w", encoding="utf-8").write(s)
PYEOF
rm -f "$GEN_DIR/dump.toml" "$GEN_DIR/data_dump.toml"
echo "== N64Recomp --dump-context"
if ! (cd "$GEN_DIR" && "$N64RECOMP" "$elf_cfg" --dump-context > n64recomp-dump.log 2>&1); then
    tail -20 "$GEN_DIR/n64recomp-dump.log" >&2
    die "N64Recomp --dump-context failed (log: $GEN_DIR/n64recomp-dump.log)"
fi
decomp_rev="$(git -C "$DECOMP" rev-parse HEAD 2>/dev/null || echo unknown)"
mkdir -p "$SYM_DIR"
write_syms() {  # $1 = N64Recomp dump, $2 = output, $3 = what it holds
    {
        echo "# Kirby 64: The Crystal Shards (US, sha1 $EXPECTED_SHA1) -- $3."
        echo "# Names, addresses and sizes only; no game code or data."
        echo "# Exported from kirby64_decomp $decomp_rev"
        echo "# by recomp/tools/export_symbols.sh (N64Recomp --dump-context)."
        echo "# Do not edit by hand: re-export instead."
        grep -v '^# Autogenerated from an ELF via N64Recomp' "$1"
    } > "$2"
}
write_syms "$GEN_DIR/dump.toml" "$SYM_DIR/kirby.us.syms.toml" "sections and functions, N64Recomp's symbol-file input"
write_syms "$GEN_DIR/data_dump.toml" "$SYM_DIR/kirby.us.data.syms.toml" "data symbols, for tools (not used to generate code)"
echo "== wrote $SYM_DIR/kirby.us.syms.toml ($(grep -c 'name = ' "$SYM_DIR/kirby.us.syms.toml") names)"
echo "== wrote $SYM_DIR/kirby.us.data.syms.toml ($(grep -c 'name = ' "$SYM_DIR/kirby.us.data.syms.toml") names)"
echo "== next: rebuild halberd-recomp, run it with the ROM (tools/coverage), commit recomp/symbols/"
