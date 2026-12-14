#!/usr/bin/env bash
# Generate recomp/RecompiledFuncs/ (N64Recomp output) from our Kirby 64 decomp.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   recomp/tools/generate.sh [--build-decomp]
#
# The decomp checkout is READ ONLY to this script: it reads the decomp's
# finished build (objects, linker script, ROM) and writes nothing there.
# Everything it produces goes under recomp/ (gen/ and RecompiledFuncs/).
#
# Steps:
#   1. check the decomp's build exists and its ROM is byte-exact (with
#      --build-decomp only: first build it -- the one mode that writes into
#      the decomp checkout, so it is never the default)
#   2. repeat the decomp's own final link (taken from `make -n`, a dry run)
#      with --emit-relocs, writing recomp/gen/kirby.us.elf and .map
#   3. check the ELF-derived parts of recomp/kirby64.toml against that ELF
#   4. run N64Recomp (third_party/N64Recomp/build/N64Recomp, unmodified) with
#      recomp/kirby64.toml, writing recomp/RecompiledFuncs/
#   5. sanity-check the output and print counts
#
# Environment:
#   KIRBY64_DECOMP   decomp checkout (default: <HALBERD>/../kirby64_decomp)
#   N64RECOMP        N64Recomp binary (default: third_party/N64Recomp/build/N64Recomp)
#   JOBS             make -j for the decomp build (default: nproc)
#
# The decomp needs baserom.us.z64 (sha1 6cea2d46...) in its root. Neither the
# ELF nor the generated C may be committed: both are derived from the ROM.

set -euo pipefail

EXPECTED_SHA1=6cea2d46b929a3bb347b060a77fccc83526fb855

RECOMP_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
HALBERD_DIR="$(CDPATH= cd -- "$RECOMP_DIR/.." && pwd)"
DECOMP="${KIRBY64_DECOMP:-$HALBERD_DIR/../kirby64_decomp}"
N64RECOMP="${N64RECOMP:-$HALBERD_DIR/third_party/N64Recomp/build/N64Recomp}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
GEN_DIR="$RECOMP_DIR/gen"
OUT_DIR="$RECOMP_DIR/RecompiledFuncs"
CONFIG="$RECOMP_DIR/kirby64.toml"

BUILD=0
for arg in "$@"; do
    case "$arg" in
        --build-decomp) BUILD=1 ;;
        --no-build) BUILD=0 ;;  # the default; accepted for old command lines
        -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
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

# ---------------------------------------------------------------- 4. N64Recomp
mkdir -p "$OUT_DIR"
find "$OUT_DIR" -maxdepth 1 -type f \( -name 'funcs*.c' -o -name 'funcs.h' -o -name 'lookup.cpp' \
     -o -name 'recomp_overlays.inl' -o -name '*.tmp' \) -delete
echo "== N64Recomp $CONFIG"
if ! "$N64RECOMP" "$CONFIG" > "$GEN_DIR/n64recomp.log" 2> "$GEN_DIR/n64recomp.err"; then
    tail -20 "$GEN_DIR/n64recomp.err" >&2
    die "N64Recomp failed (full log: $GEN_DIR/n64recomp.log, $GEN_DIR/n64recomp.err)"
fi

# ---------------------------------------------------------------- 5. checks
for f in funcs.h lookup.cpp recomp_overlays.inl; do
    [ -s "$OUT_DIR/$f" ] || die "N64Recomp did not write $f"
done
python3 "$RECOMP_DIR/tools/kirby64_recomp_report.py" "$OUT_DIR" "$GEN_DIR" | tee "$GEN_DIR/report.txt"
