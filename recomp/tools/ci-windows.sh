#!/usr/bin/env bash
# Host-only build and smoke test of halberd-recomp on Windows x64, run from
# Git Bash: what the "windows" job of .github/workflows/recomp-host.yml runs
# after fetching the dependencies. Needs neither the ROM nor the decomp.
#
#   recomp/tools/ci-windows.sh [DEPS_DIR] [BUILD_DIR]
#
#   DEPS_DIR   the pinned clones from recomp/deps.sh (default <repo>/third_party)
#   BUILD_DIR  default recomp/build-ci
#
# Needs the Visual Studio x64 developer environment (vcvars64.bat; in CI
# ilammy/msvc-dev-cmd) with Visual Studio's "C++ Clang tools for Windows"
# (clang-cl, lld-link), plus CMake, Ninja and Python 3 on PATH; ccache is
# used when present.
#
# Steps: librashader (tools/librashader.sh, into HALBERD_LIBRASHADER_DIR,
# default BUILD_DIR/librashader; built with Visual Studio's own compiler and
# a pinned Rust), configure with clang-cl, build, check --version (which
# also proves SDL2.dll and RT64's dxcompiler.dll load), --check-recompiler
# and --check-filters (reported, not counted: see below),
# check that a fresh data directory gets a settings.toml and that a broken
# one is reported and survived (no ROM: these runs end with exit code 2 at
# the ROM lookup, after the settings are read), optionally --renderer-test
# (below), then `cmake --install` into a scratch prefix and check it.
#
# HALBERD_CI_RENDERER lists the renderer tests to run, one per graphics API
# (settings.toml [graphics] api), each with an optional mode:
#   "Vulkan D3D12:setup"   Vulkan must pass; D3D12 must come up
#   API         the test must pass
#   API:setup   RT64 must bring the API up (device, swap chain, pipelines);
#               drawing may then fail. For D3D12 on WARP, the GPU-less
#               runners' only D3D12 device: RT64's first frame crashes inside
#               D3D12Core, called from RT64::NativeTarget::copyFromRAM (the
#               upload of a framebuffer read back from RDRAM).
#   API:try     run and report, never fail
# Unset or "none" skips them. Without a GPU, D3D12 runs on WARP ("Microsoft
# Basic Render Driver") and Vulkan on a software driver such as Mesa's
# lavapipe (registered with the Vulkan loader; in an elevated process the
# loader ignores VK_DRIVER_FILES). When a test does not pass and the Windows
# SDK's cdb is installed, it is run again under cdb to print the crashing
# stack.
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
RENDERERS=${HALBERD_CI_RENDERER:-none}
CDB="/c/Program Files (x86)/Windows Kits/10/Debuggers/x64/cdb.exe"

step() { echo; echo "== $*"; }
# Never open the ROM dialog or error windows: nobody is there to answer.
export HALBERD_NO_DIALOGS=1
fail() { echo "FAIL: $*" >&2; exit 1; }
# Paths for native programs (CMake, the game): C:/... form.
win() { cygpath -m "$1"; }

launcher=()
if command -v ccache >/dev/null 2>&1; then
  launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

step "toolchain"
command -v clang-cl >/dev/null || fail "clang-cl not on PATH (Visual Studio's C++ Clang tools, developer environment)"
clang-cl --version | head -1
cmake --version | head -1
echo "ninja $(ninja --version)"
PY=$(command -v python3 || command -v python || command -v py) || fail "no Python on PATH"
"$PY" --version

step "librashader (tools/librashader.sh: the pinned library the shader filters load)"
# Not counted: without the library this build has no shader filters.
LIBRASHADER_DIR=${HALBERD_LIBRASHADER_DIR:-$BUILD/librashader}
LIBRASHADER=""
if "$RECOMP/tools/librashader.sh" "$LIBRASHADER_DIR" 2>&1 | tee "$WORK/librashader.txt"; then
  LIBRASHADER=$(tail -1 "$WORK/librashader.txt")
fi
if [ -z "$LIBRASHADER" ] || [ ! -f "$LIBRASHADER" ]; then
  LIBRASHADER=""
  echo "::warning::librashader could not be made; this build has no shader filters"
fi

step "configure (clang-cl)"
cmake -S "$(win "$RECOMP")" -B "$(win "$BUILD")" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_LINKER=lld-link \
  -DCMAKE_EXE_LINKER_FLAGS="/machine:x64 /DEBUG" \
  "${launcher[@]}" \
  -DHALBERD_DEPS_DIR="$(win "$DEPS")" \
  -DHALBERD_LIBRASHADER="${LIBRASHADER:+$(win "$LIBRASHADER")}"

step "build"
ninja -C "$(win "$BUILD")" halberd-recomp
BIN=$BUILD/halberd-recomp.exe
for f in halberd-recomp.exe SDL2.dll dxcompiler.dll dxil.dll $(included_mods mods/) cheats/crystals.toml filters/texture/scalefx.slangp filters/screen/crt-lottes.slangp ${LIBRASHADER:+librashader.dll}; do
  [ -f "$BUILD/$f" ] || fail "not in the build directory: $f"
done

step "--version"
"$BIN" --version | tee "$WORK/version.txt"
grep -q "game code : recompiled from your ROM at start" "$WORK/version.txt" || fail "--version does not describe the game code"

step "--check-recompiler (the live recompiler on a blank image: config, symbol file, native code generator)"
"$BIN" --check-recompiler --data-dir "$(win "$WORK/recompiler-data")" > "$WORK/recompiler.txt" 2>&1 \
  || { cat "$WORK/recompiler.txt"; fail "--check-recompiler failed"; }
grep -q "recompiler check passed" "$WORK/recompiler.txt" || { cat "$WORK/recompiler.txt"; fail "the recompiler check did not pass"; }
grep "game code:" "$WORK/recompiler.txt"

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

# Reported, not counted: a librashader.dll that does not load leaves the
# filters off and the game as it was (the Linux job counts it).
step "--check-filters (librashader.dll and the shipped presets; reported only)"
rc=0
timeout 120 "$BIN" --check-filters --data-dir "$(win "$WORK/filters-data")" > "$WORK/filters.txt" 2>&1 || rc=$?
cat "$WORK/filters.txt"
echo "--check-filters: exit code $rc"

step "settings file: written with the defaults to a fresh data directory"
run_no_rom "$WORK/fresh.txt" --data-dir "$(win "$WORK/data")"
[ -s "$WORK/data/settings.toml" ] || fail "no settings.toml written to the data directory"
grep -q '^\[graphics\]' "$WORK/data/settings.toml" || fail "settings.toml lacks [graphics]"
grep -q 'settings in effect:' "$WORK/fresh.txt" || fail "no settings summary"

step "settings file: a broken one is reported and left alone"
printf '[window]\nwidth = "wide"\n[graphics]\nmsaa = "16x"\n[nonsense]\nx = 1\n' > "$WORK/bad.toml"
cp "$WORK/bad.toml" "$WORK/bad.orig"
run_no_rom "$WORK/bad.txt" --data-dir "$(win "$WORK/data")" --settings "$(win "$WORK/bad.toml")"
grep -q '\[window\] width: expected a whole number; using the default (960)' "$WORK/bad.txt" || fail "no warning for width"
grep -q '\[graphics\] msaa: "16x" is not one of' "$WORK/bad.txt" || fail "no warning for msaa"
grep -q 'unknown section \[nonsense\]' "$WORK/bad.txt" || fail "no warning for the unknown section"
cmp -s "$WORK/bad.toml" "$WORK/bad.orig" || fail "the broken settings file was rewritten"

# renderer_test API MODE: --renderer-test with [graphics] api = API.
renderer_test() {
  local api=$1 mode=$2 lower dir out rc=0
  lower=$(echo "$api" | tr '[:upper:]' '[:lower:]')
  dir=$WORK/renderer-$lower
  out=$WORK/renderer-$lower.txt
  mkdir -p "$dir"
  printf '[graphics]\napi = "%s"\n' "$lower" > "$dir/settings.toml"
  step "--renderer-test, api = \"$lower\"${mode:+ ($mode)}"
  (cd "$WORK" && timeout 120 "$BIN" --data-dir "$(win "$dir")" --renderer-test=5) > "$out" 2>&1 || rc=$?
  cat "$out"
  echo "exit code $rc"
  if [ "$rc" -eq 0 ] && grep -q "RT64 ready: API $api" "$out" && grep -q 'renderer test passed' "$out"; then
    echo "renderer test with $api: passed"
    return 0
  fi
  if [ -x "$CDB" ]; then
    step "the $api renderer test again, under cdb (crashing thread first)"
    (cd "$WORK" && timeout 900 "$CDB" -G -c "sxd av; .symfix c:\\symcache; g; .reload /f D3D12Core.dll; .ecxr; kn 40; ~*kn 10; q" \
       "$(cygpath -w "$BIN")" --data-dir "$(win "$dir")" --renderer-test=5) 2>&1 \
       | grep -v '^ModLoad\|NatVis' | head -n 220 || true
  fi
  if [ "$mode" = try ]; then
    echo "renderer test with $api (try): did not pass; not counted as a failure"
    return 0
  fi
  if [ "$mode" = setup ] && grep -q "RT64 ready: API $api" "$out"; then
    echo "renderer test with $api: RT64 came up; drawing then failed (expected here, see the"
    echo "header of this script)"
    return 0
  fi
  fail "renderer test with $api did not pass"
}

if [ "$RENDERERS" = none ]; then
  step "--renderer-test: skipped (HALBERD_CI_RENDERER unset; see the header of this script)"
else
  # No sound output: the test is about the window and RT64. A driver name
  # SDL does not have makes audio_init report "SDL audio unavailable" and
  # carry on, whatever sound devices the machine has.
  export SDL_AUDIODRIVER=none
  for entry in $RENDERERS; do
    case "$entry" in
      *:*) renderer_test "${entry%%:*}" "${entry#*:}" ;;
      *) renderer_test "$entry" "" ;;
    esac
  done
fi

step "cmake --install"
cmake --install "$(win "$BUILD")" --prefix "$(win "$WORK/prefix")"
for f in bin/halberd-recomp.exe bin/SDL2.dll bin/dxcompiler.dll bin/dxil.dll $(included_mods share/halberd-recomp/mods/) share/halberd-recomp/cheats/crystals.toml share/halberd-recomp/filters/texture/scalefx.slangp share/halberd-recomp/filters/screen/crt-lottes.slangp \
         ${LIBRASHADER:+bin/librashader.dll share/doc/halberd-recomp/licenses/librashader.txt} \
         share/doc/halberd-recomp/README.md share/doc/halberd-recomp/COPYING \
         share/doc/halberd-recomp/licenses/rt64.txt share/doc/halberd-recomp/licenses/N64ModernRuntime.txt \
         share/doc/halberd-recomp/licenses/SDL2.txt; do
  [ -e "$WORK/prefix/$f" ] || fail "not installed: $f"
done
[ -z "$(find "$WORK/prefix" -name '*.h' -o -name '*.lib' -o -name '*.cmake' | head -1)" ] \
  || fail "dependency files leaked into the install"
"$WORK/prefix/bin/halberd-recomp.exe" --version >/dev/null || fail "installed binary does not run"

step "portable package (tools/package.py)"
"$PY" "$(win "$RECOMP")/tools/package.py" --build-dir "$(win "$BUILD")" --out "$(win "$WORK/pkg")"
pkg=$(ls "$WORK"/pkg/HALBERD-v*-Windows-*.zip)
"$PY" -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" "$(win "$pkg")" "$(win "$WORK/pkgx")"
for f in halberd-recomp.exe SDL2.dll dxcompiler.dll dxil.dll recomplauncher.json README.txt COPYING licenses/rt64.txt \
         $(included_mods mods/) cheats/crystals.toml filters/texture/scalefx.slangp filters/screen/crt-lottes.slangp filters/LICENSES.txt ${LIBRASHADER:+librashader.dll licenses/librashader.txt}; do
  [ -e "$WORK/pkgx/$f" ] || fail "not in the package: $f"
done
grep -q '"halberd-recomp.exe"' "$WORK/pkgx/recomplauncher.json" || fail "recomplauncher.json does not start halberd-recomp.exe"
# A windowed program (no console): its redirected output still arrives.
"$WORK/pkgx/halberd-recomp.exe" --version > "$WORK/pkgver.txt" || fail "the packaged program does not run"
grep -q "game code : recompiled from your ROM at start" "$WORK/pkgver.txt" \
  || fail "the packaged program does not run (or its output is lost)"

step "installer (installer/): installs those files, updates and removes them"
ninja -C "$BUILD" halberd-setup
stub=$BUILD/installer/halberd-setup.exe
"$PY" "$(win "$RECOMP")/tools/release.py" setup "$(win "$stub")" "$(win "$pkg")" "$(win "$WORK/setup.exe")"
to=$WORK/installed/HALBERD
"$WORK/setup.exe" --quiet --folder "$(win "$to")" --no-start-menu || fail "the installer failed"
diff -r -x installed-files.txt -x halberd-setup.exe "$WORK/pkgx" "$to" || fail "the installer changed or left out files"
echo mine > "$to/mine.txt"
"$WORK/setup.exe" --quiet --folder "$(win "$to")" --no-start-menu || fail "installing over it failed"
"$to/halberd-setup.exe" --remove --quiet || fail "the uninstaller failed"
sleep 3  # (on another drive than Windows' temporary files its own file goes a moment later)
[ "$(cd "$to" && find . -type f)" = "./mine.txt" ] || fail "the uninstaller left files, or took one that is not HALBERD's"

# CI keeps the download that passed the checks above (HALBERD_CI_PACKAGE_OUT,
# uploaded by .github/workflows/recomp-host.yml), and the installer without files.
if [ -n "$PACKAGE_OUT" ]; then
  mkdir -p "$PACKAGE_OUT-setup"
  cp "$stub" "$PACKAGE_OUT-setup/"
  cp -R "$WORK/pkgx/." "$PACKAGE_OUT/"
  ls -la "$PACKAGE_OUT"
fi

echo
echo "ci-windows: all checks passed"
