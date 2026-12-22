#!/usr/bin/env bash
# Host-only build and smoke test of halberd-recomp on macOS (Apple silicon or
# Intel): what the "macos" job of .github/workflows/recomp-host.yml runs
# after fetching the dependencies. Needs neither the ROM nor the decomp.
#
#   recomp/tools/ci-macos.sh [DEPS_DIR] [BUILD_DIR]
#
#   DEPS_DIR   the pinned clones from recomp/deps.sh (default <repo>/third_party)
#   BUILD_DIR  default recomp/build-ci
#
# Needs Xcode (Apple clang, and the Metal compiler RT64's shaders are built
# with: `xcrun -sdk macosx metal`), CMake, Ninja, Python 3 and SDL2
# (Homebrew: `brew install cmake ninja sdl2`); ccache is used when present.
#
# Steps: librashader (tools/librashader.sh: the release's pinned build, into
# HALBERD_LIBRASHADER_DIR, default BUILD_DIR/librashader), configure, build,
# check --version, --check-recompiler and --check-filters (reported, not
# counted),
# check that a fresh data directory gets a settings.toml and that a broken
# one is reported and survived (no ROM: these runs end with exit code 2 at
# the ROM lookup, after the settings are read), optionally --renderer-test
# (below), then `cmake --install` into a scratch prefix and check it.
#
# HALBERD_CI_RENDERER selects the renderer test (settings.toml [graphics]
# api = Metal):
#   unset/none   skipped
#   Metal        it must pass
#   Metal:setup  RT64 must bring Metal up (device, swap chain); drawing may
#                then stop at the one known limit of the GitHub runners'
#                virtual GPU ("Apple Paravirtual device"): its blit encoder
#                does not implement sampleCountersInBuffer, which RT64 uses
#                for its per-frame GPU timestamps, and asserts. Any other
#                outcome fails.
#   Metal:try    run and report, never fail
#
# Written for macOS's bash 3.2 as well.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

RECOMP=$(cd "$(dirname "$0")/.." && pwd)
included_mods() { (cd "$RECOMP/mods" && for m in */mod.json; do echo "$1$m"; done); }
ROOT=$(cd "$RECOMP/.." && pwd)
DEPS=${1:-$ROOT/third_party}
BUILD=${2:-$RECOMP/build-ci}
# Where CI keeps the finished download (optional; relative to the current
# directory, made absolute before anything changes it).
PACKAGE_OUT=""
if [ -n "${HALBERD_CI_PACKAGE_OUT:-}" ]; then
  mkdir -p "$HALBERD_CI_PACKAGE_OUT"
  PACKAGE_OUT=$(cd "$HALBERD_CI_PACKAGE_OUT" && pwd)
fi
WORK=$(mktemp -d "${TMPDIR:-/tmp}/halberd-ci.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
RENDERER=${HALBERD_CI_RENDERER:-none}

step() { echo; echo "== $*"; }
# Never open the ROM dialog or error windows: nobody is there to answer.
export HALBERD_NO_DIALOGS=1
fail() { echo "FAIL: $*" >&2; exit 1; }
# `timeout` is not part of macOS.
with_timeout() { local s=$1; shift; perl -e 'alarm shift; exec @ARGV' "$s" "$@"; }

launcher=""
if command -v ccache >/dev/null 2>&1; then
  launcher=ccache
fi

step "toolchain"
xcodebuild -version 2>/dev/null | sed -n 1p || true
"${CXX:-clang++}" --version | head -1
xcrun -sdk macosx metal --version 2>&1 | head -1 || fail "no Metal compiler (xcrun -sdk macosx metal); RT64's shaders need it"
cmake --version | head -1
echo "ninja $(ninja --version)"

step "librashader (tools/librashader.sh: the pinned library the shader filters load)"
# Not counted: without the library this build has no shader filters.
LIBRASHADER_DIR=${HALBERD_LIBRASHADER_DIR:-$BUILD/librashader}
LIBRASHADER=""
if "$RECOMP/tools/librashader.sh" "$LIBRASHADER_DIR" 2>&1 | tee "$WORK/librashader.txt"; then
  LIBRASHADER=$(tail -1 "$WORK/librashader.txt")
fi
if [ -z "$LIBRASHADER" ] || [ ! -f "$LIBRASHADER" ]; then
  LIBRASHADER=""
  echo "::warning::librashader could not be fetched; this build has no shader filters"
fi

step "configure"
cmake -S "$RECOMP" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
  -DCMAKE_C_COMPILER_LAUNCHER="$launcher" -DCMAKE_CXX_COMPILER_LAUNCHER="$launcher" \
  -DCMAKE_OBJC_COMPILER_LAUNCHER="$launcher" -DCMAKE_OBJCXX_COMPILER_LAUNCHER="$launcher" \
  -DHALBERD_DEPS_DIR="$DEPS" \
  -DHALBERD_LIBRASHADER="$LIBRASHADER"

step "build"
ninja -C "$BUILD" halberd-recomp
BIN=$BUILD/halberd-recomp
file "$BIN"

step "--version"
"$BIN" --version | tee "$WORK/version.txt"
grep -q "game code : recompiled from your ROM at start" "$WORK/version.txt" || fail "--version does not describe the game code"

step "--check-recompiler (the live recompiler on a blank image: config, symbol file, native code generator)"
with_timeout 300 "$BIN" --check-recompiler --data-dir "$WORK/recompiler-data" > "$WORK/recompiler.txt" 2>&1 \
  || { cat "$WORK/recompiler.txt"; fail "--check-recompiler failed"; }
grep -q "recompiler check passed" "$WORK/recompiler.txt" || { cat "$WORK/recompiler.txt"; fail "the recompiler check did not pass"; }
grep "game code:" "$WORK/recompiler.txt"

# Reported, not counted: a librashader.dylib that does not load leaves the
# filters off and the game as it was (the Linux job counts it). Metal has
# no screen or shader texture filters yet; xBRZ (CPU) works.
step "--check-filters (librashader.dylib and the shipped presets; reported only)"
[ -f "$BUILD/filters/texture/scalefx.slangp" ] || fail "the filters are not next to the program"
if [ -n "$LIBRASHADER" ]; then
  [ -f "$BUILD/librashader.dylib" ] || fail "librashader.dylib is not next to the program"
fi
rc=0
with_timeout 60 "$BIN" --check-filters --data-dir "$WORK/filters-data" > "$WORK/filters.txt" 2>&1 || rc=$?
cat "$WORK/filters.txt"
echo "--check-filters: exit code $rc"

# Without a ROM (none next to the binary, none in the working directory,
# KIRBY_ROM unset, fresh data directory) the program stops with exit code 2
# right after reading the settings.
run_no_rom() {
  local out=$1
  shift
  local rc=0
  (cd "$WORK" && env -u KIRBY_ROM "$BIN" "$@") > "$out" 2>&1 || rc=$?
  cat "$out"
  [ "$rc" -eq 2 ] || fail "expected exit code 2 (no ROM), got $rc"
  grep -q 'no usable Kirby 64 ROM' "$out" || fail "no 'no usable Kirby 64 ROM' message"
}

step "settings file: written with the defaults to a fresh data directory"
run_no_rom "$WORK/fresh.txt" --data-dir "$WORK/data"
[ -s "$WORK/data/settings.toml" ] || fail "no settings.toml written to the data directory"
grep -q '^\[graphics\]' "$WORK/data/settings.toml" || fail "settings.toml lacks [graphics]"
grep -q 'settings in effect:' "$WORK/fresh.txt" || fail "no settings summary"

step "settings file: a broken one is reported and left alone"
printf '[window]\nwidth = "wide"\n[graphics]\nmsaa = "16x"\n[nonsense]\nx = 1\n' > "$WORK/bad.toml"
cp "$WORK/bad.toml" "$WORK/bad.orig"
run_no_rom "$WORK/bad.txt" --data-dir "$WORK/data" --settings "$WORK/bad.toml"
grep -q '\[window\] width: expected a whole number; using the default (960)' "$WORK/bad.txt" || fail "no warning for width"
grep -q '\[graphics\] msaa: "16x" is not one of' "$WORK/bad.txt" || fail "no warning for msaa"
grep -q 'unknown section \[nonsense\]' "$WORK/bad.txt" || fail "no warning for the unknown section"
cmp -s "$WORK/bad.toml" "$WORK/bad.orig" || fail "the broken settings file was rewritten"

case "$RENDERER" in
  none|"")
    step "--renderer-test: skipped (HALBERD_CI_RENDERER unset; see the header of this script)"
    ;;
  *)
    api=${RENDERER%%:*}
    mode=""
    case "$RENDERER" in *:*) mode=${RENDERER#*:} ;; esac
    lower=$(echo "$api" | tr '[:upper:]' '[:lower:]')
    step "--renderer-test, api = \"$lower\"${mode:+ ($mode)}"
    # No sound output: the test is about the window and RT64. A driver name
    # SDL does not have makes audio_init report "SDL audio unavailable" and
    # carry on, whatever sound devices the machine has.
    export SDL_AUDIODRIVER=none
    mkdir -p "$WORK/rdata"
    printf '[graphics]\napi = "%s"\n' "$lower" > "$WORK/rdata/settings.toml"
    rc=0
    (cd "$WORK" && with_timeout 120 "$BIN" --data-dir "$WORK/rdata" --renderer-test=5) \
      > "$WORK/renderer.txt" 2>&1 || rc=$?
    cat "$WORK/renderer.txt"
    echo "exit code $rc"
    if [ "$rc" -eq 0 ] && grep -q "RT64 ready: API $api" "$WORK/renderer.txt" \
       && grep -q 'renderer test passed' "$WORK/renderer.txt"; then
      echo "renderer test with $api: passed"
    elif [ "$mode" = try ]; then
      echo "renderer test with $api (try): did not pass; not counted as a failure"
    elif [ "$mode" = setup ] && grep -q "RT64 ready: API $api" "$WORK/renderer.txt" \
         && grep -q 'PGSerializerBlitCommandEncoder sampleCountersInBuffer' "$WORK/renderer.txt"; then
      echo "renderer test with $api: RT64 came up; the virtual GPU then stopped at its known"
      echo "missing sampleCountersInBuffer (see the header of this script)"
    else
      fail "renderer test with $api did not pass"
    fi
    ;;
esac

step "cmake --install"
cmake --install "$BUILD" --prefix "$WORK/prefix"
for f in bin/halberd-recomp share/doc/halberd-recomp/README.md share/doc/halberd-recomp/COPYING \
         share/doc/halberd-recomp/licenses/rt64.txt share/doc/halberd-recomp/licenses/N64ModernRuntime.txt \
         $(included_mods share/halberd-recomp/mods/) share/halberd-recomp/cheats/crystals.toml share/halberd-recomp/filters/texture/scalefx.slangp share/halberd-recomp/filters/screen/crt-lottes.slangp \
         ${LIBRASHADER:+bin/librashader.dylib share/doc/halberd-recomp/licenses/librashader.txt}; do
  [ -e "$WORK/prefix/$f" ] || fail "not installed: $f"
done
[ -z "$(find "$WORK/prefix" -name '*.h' -o -name '*.a' -o -name '*.cmake' | head -1)" ] \
  || fail "dependency files leaked into the install"
"$WORK/prefix/bin/halberd-recomp" --version >/dev/null || fail "installed binary does not run"

step "portable package (tools/package.py)"
python3 "$RECOMP/tools/package.py" --build-dir "$BUILD" --out "$WORK/pkg"
pkg=$(ls "$WORK"/pkg/HALBERD-v*-macOS-*.zip)
mkdir "$WORK/pkgx" && ditto -x -k "$pkg" "$WORK/pkgx"
APP=$WORK/pkgx/HALBERD.app
for f in HALBERD.app/Contents/MacOS/halberd-recomp HALBERD.app/Contents/Info.plist recomplauncher.json README.txt COPYING \
         $(included_mods HALBERD.app/Contents/Resources/mods/) HALBERD.app/Contents/Resources/cheats/crystals.toml HALBERD.app/Contents/Resources/filters/texture/scalefx.slangp HALBERD.app/Contents/Resources/filters/screen/crt-lottes.slangp \
         ${LIBRASHADER:+HALBERD.app/Contents/Frameworks/librashader.dylib licenses/librashader.txt}; do
  [ -e "$WORK/pkgx/$f" ] || fail "not in the package: $f"
done
ls "$APP/Contents/Frameworks"
otool -L "$APP/Contents/MacOS/halberd-recomp"
otool -l "$APP/Contents/MacOS/halberd-recomp" | grep -A2 LC_RPATH || true
otool -L "$APP/Contents/MacOS/halberd-recomp" > "$WORK/pkgotool.txt"
! grep -E -q '/opt/homebrew|/usr/local' "$WORK/pkgotool.txt" \
  || fail "the app still links libraries outside the bundle"
codesign --verify --deep "$APP" || fail "the app's signature does not verify"
with_timeout 60 "$APP/Contents/MacOS/halberd-recomp" --version > "$WORK/pkgver.txt" \
  || fail "the packaged app does not run"
grep -q "game code : recompiled from your ROM at start" "$WORK/pkgver.txt" \
  || fail "the packaged app does not describe the game code"
# The live recompiler needs executable memory (MAP_JIT) inside the signed
# bundle too.
with_timeout 300 "$APP/Contents/MacOS/halberd-recomp" --check-recompiler --data-dir "$WORK/pkgrc" \
  > "$WORK/pkgrc.txt" 2>&1 || { cat "$WORK/pkgrc.txt"; fail "--check-recompiler failed in the packaged app"; }
# SDL (sdl2-compat loading SDL3) must come up from the bundle: the window
# line is printed once SDL created the window; the Metal path may still
# fail later on the CI's virtual GPU, so the exit code is not checked.
DYLD_PRINT_LIBRARIES=1 with_timeout 120 "$APP/Contents/MacOS/halberd-recomp" --renderer-test=1 \
  --data-dir "$WORK/pkgdata" > "$WORK/pkgrt.txt" 2>&1 || true
grep -v '^dyld' "$WORK/pkgrt.txt" || true
grep -E '^dyld.*libSDL' "$WORK/pkgrt.txt" || true
grep -q '\[halberd\] window .* created' "$WORK/pkgrt.txt" || fail "SDL did not come up from the bundled libraries"
# Homebrew's copies are still on this machine: the app must not use them.
# (Single greps: `grep | grep -q` fails under pipefail when -q stops early.)
for lib in libSDL2-2.0.0.dylib libSDL3.dylib; do
  grep -q "^dyld.*HALBERD.app/Contents/Frameworks/$lib" "$WORK/pkgrt.txt" \
    || fail "$lib was not loaded from the app bundle"
done
! grep -E -q '^dyld.*(/opt/homebrew|/usr/local)/.*libSDL' "$WORK/pkgrt.txt" \
  || fail "SDL was loaded from outside the app bundle"

# CI keeps the download that passed the checks above (HALBERD_CI_PACKAGE_OUT,
# uploaded by .github/workflows/recomp-host.yml).
if [ -n "$PACKAGE_OUT" ]; then
  cp "$pkg" "$PACKAGE_OUT/"
  ls -la "$PACKAGE_OUT"
fi

echo
echo "ci-macos: all checks passed"
