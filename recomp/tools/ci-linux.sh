#!/usr/bin/env bash
# Host-only build and smoke test of halberd-recomp on Linux: exactly what
# .github/workflows/recomp-host.yml runs after fetching the dependencies.
# Needs neither the ROM nor the decomp.
#
#   recomp/tools/ci-linux.sh [DEPS_DIR] [BUILD_DIR]
#
#   DEPS_DIR   the pinned clones from recomp/deps.sh (default <repo>/third_party)
#   BUILD_DIR  default recomp/build-ci (a separate tree: the CI build must
#              not overwrite a full build in recomp/build)
#
# Steps: configure, build, check --version and --check-recompiler,
# run --renderer-test on Mesa lavapipe (under xvfb-run unless DISPLAY is
# set), check that a fresh data directory gets a settings.toml and that a
# broken one is reported and survived, then `cmake --install` into a scratch
# prefix and check the installed files.
#
# Packages (Debian/Ubuntu): cmake ninja-build clang lld python3 libsdl2-dev
#   libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev mesa-vulkan-drivers
#   xvfb xauth (ccache optional)
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

RECOMP=$(cd "$(dirname "$0")/.." && pwd)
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

step() { echo; echo "== $*"; }
# Never open the ROM dialog or error windows: nobody is there to answer.
export HALBERD_NO_DIALOGS=1
fail() { echo "FAIL: $*" >&2; exit 1; }

launcher=()
if command -v ccache >/dev/null 2>&1; then
  launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

step "configure"
cmake -S "$RECOMP" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
  "${launcher[@]}" \
  -DHALBERD_DEPS_DIR="$DEPS"

step "build"
ninja -C "$BUILD" halberd-recomp
BIN=$BUILD/halberd-recomp

step "--version"
"$BIN" --version | tee "$WORK/version.txt"
grep -q "game code : recompiled from your ROM at start" "$WORK/version.txt" || fail "--version does not describe the game code"

step "--check-recompiler (the live recompiler on a blank image: config, symbol file, native code generator)"
"$BIN" --check-recompiler --data-dir "$WORK/recompiler-data" > "$WORK/recompiler.txt" 2>&1 \
  || { cat "$WORK/recompiler.txt"; fail "--check-recompiler failed"; }
grep -q "recompiler check passed" "$WORK/recompiler.txt" || { cat "$WORK/recompiler.txt"; fail "the recompiler check did not pass"; }
grep "game code:" "$WORK/recompiler.txt"

# Mesa's software Vulkan driver; the file name differs between releases.
if [ -z "${VK_ICD_FILENAMES:-}" ]; then
  for icd in /usr/share/vulkan/icd.d/lvp_icd.json /usr/share/vulkan/icd.d/lvp_icd.x86_64.json; do
    if [ -f "$icd" ]; then export VK_ICD_FILENAMES=$icd; break; fi
  done
fi
[ -n "${VK_ICD_FILENAMES:-}" ] || fail "no lavapipe ICD found (install mesa-vulkan-drivers)"
export SDL_AUDIODRIVER=dummy
export LP_NUM_THREADS=${LP_NUM_THREADS:-2}

with_display() {
  if [ -n "${DISPLAY:-}" ]; then
    "$@"
  else
    xvfb-run -a -s "-screen 0 1280x1024x24" "$@"
  fi
}

step "--renderer-test (lavapipe, fresh data directory)"
with_display "$BIN" --data-dir "$WORK/data" --renderer-test=5 2>&1 | tee "$WORK/renderer.txt"
grep -q 'RT64 ready: API Vulkan' "$WORK/renderer.txt" || fail "RT64 did not come up"
grep -q 'renderer test passed' "$WORK/renderer.txt" || fail "renderer test did not pass"
[ -s "$WORK/data/settings.toml" ] || fail "no settings.toml written to the data directory"
grep -q '^\[graphics\]' "$WORK/data/settings.toml" || fail "settings.toml lacks [graphics]"

step "--renderer-test with a broken settings file (must warn and carry on)"
printf '[window]\nwidth = "wide"\n[graphics]\nmsaa = "16x"\n[nonsense]\nx = 1\n' > "$WORK/bad.toml"
cp "$WORK/bad.toml" "$WORK/bad.orig"
with_display "$BIN" --data-dir "$WORK/data" --settings "$WORK/bad.toml" --renderer-test=1 > "$WORK/bad.txt" 2>&1 \
  || { cat "$WORK/bad.txt"; fail "a broken settings file stopped the program"; }
cat "$WORK/bad.txt"
grep -q '\[window\] width: expected a whole number; using the default (960)' "$WORK/bad.txt" || fail "no warning for width"
grep -q '\[graphics\] msaa: "16x" is not one of' "$WORK/bad.txt" || fail "no warning for msaa"
grep -q 'unknown section \[nonsense\]' "$WORK/bad.txt" || fail "no warning for the unknown section"
cmp -s "$WORK/bad.toml" "$WORK/bad.orig" || fail "the broken settings file was rewritten"

step "cmake --install"
cmake --install "$BUILD" --prefix "$WORK/prefix"
for f in bin/halberd-recomp share/doc/halberd-recomp/README.md share/doc/halberd-recomp/COPYING \
         share/doc/halberd-recomp/licenses/rt64.txt share/doc/halberd-recomp/licenses/N64ModernRuntime.txt \
         share/applications/halberd-recomp.desktop share/icons/hicolor/scalable/apps/halberd-recomp.svg; do
  [ -e "$WORK/prefix/$f" ] || fail "not installed: $f"
done
[ -z "$(find "$WORK/prefix" -name '*.h' -o -name '*.a' -o -name '*.cmake' | head -1)" ] \
  || fail "dependency files leaked into the install"
"$WORK/prefix/bin/halberd-recomp" --version >/dev/null || fail "installed binary does not run"

step "portable package (tools/package.py)"
python3 "$RECOMP/tools/package.py" --build-dir "$BUILD" --out "$WORK/pkg"
pkg=$(ls "$WORK"/pkg/HALBERD-v*-Linux-*.tar.xz)
mkdir "$WORK/pkgx" && tar -xJf "$pkg" -C "$WORK/pkgx"
for f in halberd-recomp lib/libSDL2-2.0.so.0 recomplauncher.json README.txt COPYING licenses/rt64.txt; do
  [ -e "$WORK/pkgx/$f" ] || fail "not in the package: $f"
done
python3 - "$WORK/pkgx/recomplauncher.json" <<'PYEOF' || fail "recomplauncher.json is wrong"
import json, sys
m = json.load(open(sys.argv[1]))
assert m["format"] == 1 and m["start"]["program"] == ["halberd-recomp"], m
assert m["start"]["args"] == ["--rom={input:game}"] and m["inputs"][0]["id"] == "game", m
PYEOF
ldd "$WORK/pkgx/halberd-recomp" > "$WORK/pkgldd.txt"
grep -q "$WORK/pkgx/lib/libSDL2-2.0.so.0" "$WORK/pkgldd.txt" \
  || fail "the packaged program does not load its bundled SDL2"
"$WORK/pkgx/halberd-recomp" --version > "$WORK/pkgver.txt" || fail "packaged binary does not run"
grep -q "game code : recompiled from your ROM at start" "$WORK/pkgver.txt" || fail "packaged binary does not describe the game code"

# CI keeps the download that passed the checks above (HALBERD_CI_PACKAGE_OUT,
# uploaded by .github/workflows/recomp-host.yml).
if [ -n "$PACKAGE_OUT" ]; then
  cp "$pkg" "$PACKAGE_OUT/"
  ls -la "$PACKAGE_OUT"
fi

echo
echo "ci-linux: all checks passed"
