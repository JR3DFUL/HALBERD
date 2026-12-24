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
# Steps: librashader (tools/librashader.sh, into HALBERD_LIBRASHADER_DIR,
# default BUILD_DIR/librashader), configure, build, check --version,
# --check-recompiler and --check-filters, run --renderer-test on Mesa
# lavapipe (under xvfb-run unless DISPLAY is set), with a screen filter too,
# check that a fresh data directory gets a settings.toml and that a broken
# one is reported and survived, then `cmake --install` into a scratch prefix
# and check the installed files, then the portable package.
#
# HALBERD_CI_APPIMAGE=1 also makes the AppImage of the package's folder
# (tools/package.py --appimage; needs mksquashfs and unsquashfs, and curl
# for the pinned runtime) and checks it the way RecompLauncher uses it:
# unpacked (unsquashfs at the payload's offset), started as
# `env -u APPIMAGE <folder>/AppRun` from another directory, writing nothing
# into that folder.
#
# Packages (Debian/Ubuntu): cmake ninja-build clang lld python3 libsdl2-dev
#   libvulkan-dev libgtk-3-dev libx11-dev libxrandr-dev mesa-vulkan-drivers
#   xvfb xauth (ccache optional; squashfs-tools and curl for the AppImage)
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

step() { echo; echo "== $*"; }
# Never open the ROM dialog or error windows: nobody is there to answer.
export HALBERD_NO_DIALOGS=1
fail() { echo "FAIL: $*" >&2; exit 1; }

launcher=()
if command -v ccache >/dev/null 2>&1; then
  launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

step "librashader (tools/librashader.sh: the pinned library the shader filters load)"
# Not counted: without the library this build has no shader filters (the
# menu says so) and the rest is checked as before.
LIBRASHADER_DIR=${HALBERD_LIBRASHADER_DIR:-$BUILD/librashader}
LIBRASHADER=""
if CC="${CC:-clang}" CXX="${CXX:-clang++}" "$RECOMP/tools/librashader.sh" "$LIBRASHADER_DIR" 2>&1 | tee "$WORK/librashader.txt"; then
  LIBRASHADER=$(tail -1 "$WORK/librashader.txt")
fi
if [ -z "$LIBRASHADER" ] || [ ! -f "$LIBRASHADER" ]; then
  LIBRASHADER=""
  echo "::warning::librashader could not be made; this build has no shader filters"
fi

step "configure"
cmake -S "$RECOMP" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
  "${launcher[@]}" \
  -DHALBERD_DEPS_DIR="$DEPS" \
  -DHALBERD_LIBRASHADER="$LIBRASHADER"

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

if [ -n "$LIBRASHADER" ]; then
step "--check-filters (librashader next to the program, the shipped presets)"
[ -f "$BUILD/librashader.so" ] || fail "no librashader.so next to the program"
"$BIN" --check-filters --data-dir "$WORK/filters-data" > "$WORK/filters.txt" 2>&1 \
  || { cat "$WORK/filters.txt"; fail "--check-filters failed"; }
cat "$WORK/filters.txt"
grep -q "filters check passed" "$WORK/filters.txt" || fail "the filters check did not pass"
grep -q "runtimes: Vulkan" "$WORK/filters.txt" || fail "librashader has no Vulkan runtime"
fi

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

if [ -n "$LIBRASHADER" ]; then
step "--renderer-test with a screen filter (librashader makes the shipped CRT preset's chain on lavapipe)"
printf '[graphics]\nscreen_filter_preset = "crt-lottes.slangp"\ntexture_filter_preset = "scalefx.slangp"\n' > "$WORK/filter.toml"
with_display "$BIN" --data-dir "$WORK/data" --settings "$WORK/filter.toml" --renderer-test=10 > "$WORK/filter.txt" 2>&1 \
  || { cat "$WORK/filter.txt"; fail "the renderer test with a screen filter failed"; }
grep 'filters:' "$WORK/filter.txt"
grep -q 'renderer test passed' "$WORK/filter.txt" || { cat "$WORK/filter.txt"; fail "renderer test with a screen filter did not pass"; }
grep -q 'filters: screen filter on: crt-lottes.slangp' "$WORK/filter.txt" \
  || { cat "$WORK/filter.txt"; fail "the screen filter did not come on"; }
fi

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
         share/doc/halberd-recomp/licenses/rt64.txt share/doc/halberd-recomp/licenses/LuckiestGuy.txt share/doc/halberd-recomp/licenses/N64ModernRuntime.txt \
         $(included_mods share/halberd-recomp/mods/) share/halberd-recomp/cheats/crystals.toml share/halberd-recomp/filters/texture/scalefx.slangp share/halberd-recomp/filters/screen/crt-lottes.slangp \
         ${LIBRASHADER:+share/doc/halberd-recomp/licenses/librashader.txt lib/halberd-recomp/librashader.so} \
         share/applications/halberd-recomp.desktop share/icons/hicolor/256x256/apps/halberd-recomp.png; do
  [ -e "$WORK/prefix/$f" ] || fail "not installed: $f"
done
[ -z "$(find "$WORK/prefix" -name '*.h' -o -name '*.a' -o -name '*.cmake' | head -1)" ] \
  || fail "dependency files leaked into the install"
"$WORK/prefix/bin/halberd-recomp" --version >/dev/null || fail "installed binary does not run"

step "portable package (tools/package.py)"
APPIMAGE_CHECK=${HALBERD_CI_APPIMAGE:-}
appimage_flag=()
if [ "$APPIMAGE_CHECK" = 1 ]; then
  appimage_flag=(--appimage)
fi
python3 "$RECOMP/tools/package.py" --build-dir "$BUILD" --out "$WORK/pkg" "${appimage_flag[@]}"
pkg=$(ls "$WORK"/pkg/HALBERD-v*-Linux-*.tar.xz)
mkdir "$WORK/pkgx" && tar -xJf "$pkg" -C "$WORK/pkgx"
for f in halberd-recomp lib/libSDL2-2.0.so.0 recomplauncher.json README.txt COPYING licenses/rt64.txt \
         $(included_mods mods/) cheats/crystals.toml filters/texture/scalefx.slangp filters/screen/crt-lottes.slangp filters/LICENSES.txt ${LIBRASHADER:+lib/librashader.so licenses/librashader.txt}; do
  [ -e "$WORK/pkgx/$f" ] || fail "not in the package: $f"
done
python3 - "$WORK/pkgx/recomplauncher.json" <<'PYEOF' || fail "recomplauncher.json is wrong"
import json, sys
m = json.load(open(sys.argv[1]))
assert m["format"] == 1 and "halberd-recomp" in m["start"]["program"], m
assert m["start"]["args"] == ["--rom={input:game}", "--japanese-rom={input:japanese}"] and [i["id"] for i in m["inputs"]] == ["game", "japanese"], m
PYEOF
ldd "$WORK/pkgx/halberd-recomp" > "$WORK/pkgldd.txt"
grep -q "$WORK/pkgx/lib/libSDL2-2.0.so.0" "$WORK/pkgldd.txt" \
  || fail "the packaged program does not load its bundled SDL2"
"$WORK/pkgx/halberd-recomp" --version > "$WORK/pkgver.txt" || fail "packaged binary does not run"
if [ -n "$LIBRASHADER" ]; then
"$WORK/pkgx/halberd-recomp" --check-filters --data-dir "$WORK/pkg-filters-data" > "$WORK/pkgfilters.txt" 2>&1 \
  || { cat "$WORK/pkgfilters.txt"; fail "the packaged program's --check-filters failed"; }
grep -q "librashader from $WORK/pkgx/lib/librashader.so" "$WORK/pkgfilters.txt" \
  || { cat "$WORK/pkgfilters.txt"; fail "the packaged program did not load its bundled librashader"; }
fi
grep -q "game code : recompiled from your ROM at start" "$WORK/pkgver.txt" || fail "packaged binary does not describe the game code"
cmp -s "$WORK/pkgx/recomplauncher.json" "$RECOMP/dist/recomplauncher.json" \
  || fail "the package's recomplauncher.json is not recomp/dist's"

appimage=""
if [ "$APPIMAGE_CHECK" = 1 ]; then
  step "AppImage: unpacked and started from its folder, as RecompLauncher does"
  appimage=${pkg%.tar.xz}.AppImage
  [ -f "$appimage" ] || fail "no $(basename "$appimage") next to the tarball"
  # Where the squashfs payload starts: the end of the runtime's ELF image.
  offset=$(python3 - "$appimage" <<'PYEOF'
import struct, sys
h = open(sys.argv[1], "rb").read(64)
assert h[:4] == b"\x7fELF" and h[8:11] == b"AI\x02", "not a type-2 AppImage"
shoff, = struct.unpack_from("<Q", h, 0x28)
shentsize, shnum = struct.unpack_from("<HH", h, 0x3A)
print(shoff + shentsize * shnum)
PYEOF
  ) || fail "the AppImage has no type-2 runtime"
  unsquashfs -no-progress -o "$offset" -d "$WORK/appx" "$appimage" > "$WORK/unsquashfs.txt" 2>&1 \
    || { cat "$WORK/unsquashfs.txt"; fail "unsquashfs could not unpack the AppImage at offset $offset"; }
  for f in AppRun halberd-recomp.desktop halberd-recomp.png; do
    [ -e "$WORK/appx/$f" ] || fail "not in the AppImage: $f"
  done
  [ -x "$WORK/appx/AppRun" ] || fail "the AppImage's AppRun is not executable"
  cmp -s "$WORK/appx/recomplauncher.json" "$RECOMP/dist/recomplauncher.json" \
    || fail "the AppImage's recomplauncher.json is not recomp/dist's"
  # The tarball's folder, plus AppRun, the .desktop file and the icon.
  diff -r -x AppRun -x halberd-recomp.desktop -x halberd-recomp.png -x .DirIcon "$WORK/pkgx" "$WORK/appx" \
    || fail "the AppImage does not hold the tarball's folder"
  appx=$(cd "$WORK/appx" && pwd -P)
  snapshot() { (cd "$appx" && find . -printf '%p %y %s %T@\n' | sort && find . -type f -exec sha256sum {} + | sort); }
  snapshot > "$WORK/appx-before.txt"
  mkdir -p "$WORK/elsewhere" "$WORK/home"
  # LD_DEBUG shows which SDL2 the program loads (the shell's own lines too).
  (cd "$WORK/elsewhere" && env -u APPIMAGE LD_DEBUG=libs "$appx/AppRun" --version) \
    > "$WORK/appver.txt" 2> "$WORK/appld.txt" || { cat "$WORK/appver.txt"; fail "AppRun --version failed"; }
  cat "$WORK/appver.txt"
  grep -q "game code : recompiled from your ROM at start" "$WORK/appver.txt" || fail "AppRun --version does not describe the game code"
  grep -q "init: $appx/lib/libSDL2-2.0.so.0" "$WORK/appld.txt" \
    || { grep -i sdl "$WORK/appld.txt" | head -20; fail "AppRun did not start halberd-recomp with the bundled SDL2"; }
  # As RecompLauncher starts it: its data folder in RECOMPLAUNCHER_DATA, the
  # log in halberd.log there.
  (cd "$WORK/elsewhere" && env -u APPIMAGE RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA="$WORK/rldata" \
     "$appx/AppRun" --check-recompiler) > "$WORK/apprc.txt" 2>&1 \
    || { cat "$WORK/apprc.txt" "$WORK/rldata/halberd.log"; fail "AppRun --check-recompiler failed (RecompLauncher's data folder)"; }
  grep -q "recompiler check passed" "$WORK/rldata/halberd.log" \
    || { cat "$WORK/apprc.txt" "$WORK/rldata/halberd.log"; fail "no passed recompiler check in RECOMPLAUNCHER_DATA/halberd.log"; }
  grep "game code:" "$WORK/rldata/halberd.log"
  # Without a launcher: the usual per-user place.
  (cd "$WORK/elsewhere" && env -u APPIMAGE -u RECOMPLAUNCHER -u RECOMPLAUNCHER_DATA -u HALBERD_DATA_DIR -u XDG_DATA_HOME \
     HOME="$WORK/home" "$appx/AppRun" --check-recompiler) > "$WORK/apprc2.txt" 2>&1 \
    || { cat "$WORK/apprc2.txt"; fail "AppRun --check-recompiler failed"; }
  grep -q "recompiler check passed" "$WORK/apprc2.txt" || { cat "$WORK/apprc2.txt"; fail "the recompiler check did not pass from AppRun"; }
  snapshot > "$WORK/appx-after.txt"
  cmp -s "$WORK/appx-before.txt" "$WORK/appx-after.txt" \
    || { diff "$WORK/appx-before.txt" "$WORK/appx-after.txt" | head -20; fail "the program wrote into the AppImage's folder"; }
fi

# CI keeps the download that passed the checks above (HALBERD_CI_PACKAGE_OUT,
# uploaded by .github/workflows/recomp-host.yml).
if [ -n "$PACKAGE_OUT" ]; then
  cp "$pkg" "$PACKAGE_OUT/"
  if [ -n "$appimage" ]; then
    cp "$appimage" "$PACKAGE_OUT/"
  fi
  ls -la "$PACKAGE_OUT"
fi

echo
echo "ci-linux: all checks passed"
