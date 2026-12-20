#!/usr/bin/env bash
# librashader, the library HALBERD's shader filters load at run time
# (src/shader_filters.cpp), at its pinned 0.12.0 release.
#
#   recomp/tools/librashader.sh OUT_DIR
#
# Leaves OUT_DIR/librashader.so (Linux), librashader.dll (Windows) or
# librashader.dylib (macOS) and OUT_DIR/librashader.stamp, and prints the
# library's path last; does nothing more when the stamp is already this
# script's. Configure with -DHALBERD_LIBRASHADER=<that path> to ship it.
#   Linux, Windows: built from the pinned source: its C API with only the
#     runtimes HALBERD uses (Vulkan; on Windows also Direct3D 12, so it needs
#     no D3DX9 runtime), by the pinned Rust toolchain, which rustup-init
#     (pinned by SHA-256) installs. That work (source, toolchain, build:
#     about 1.5 GB) is in OUT_DIR/work (Windows: a short path in %TEMP%, as
#     MSVC cannot open the deep paths of some crates' C files under a deep
#     folder; HALBERD_LIBRASHADER_WORK sets either) and is removed afterwards
#     (HALBERD_LIBRASHADER_KEEP=1 keeps it), so OUT_DIR stays small enough to
#     cache. Needs git, curl and a C/C++ compiler (Linux: $CC/$CXX, else
#     cc, clang or gcc; Windows: Visual Studio's, from its developer
#     environment, in Git Bash; Rust is given MSVC's link.exe by its full
#     path, as Git Bash's coreutils link comes first on PATH). Takes a few
#     minutes. If the Windows build fails,
#     the release's own DLL is taken instead, with a warning: that one also
#     needs D3DX9_43.dll (the DirectX End-User Runtime) to load.
#   macOS: the release's own build (system libraries only, signed ad hoc),
#     pinned by SHA-256.
# librashader is MPL-2.0 (or GPL-3.0); it is used unmodified.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

OUT=${1:?usage: librashader.sh OUT_DIR}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)

VERSION=0.12.0
TAG=librashader-v$VERSION
COMMIT=87e8a97b50516d997defeaa168173dcd185d4022
REPO=https://github.com/SnowflakePowered/librashader
RUST=1.88.0
RUSTUP_URL=https://static.rust-lang.org/rustup/archive/1.28.2
RELEASE_URL=$REPO/releases/download/$TAG

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
  else shasum -a 256 "$1" | cut -d' ' -f1; fi
}
fetch() {  # url file sha256
  curl -fsSL --retry 3 -o "$2.part" "$1"
  if [ "$(sha256 "$2.part")" != "$3" ]; then
    rm -f "$2.part"
    echo "error: $1 does not match its pinned SHA-256" >&2
    exit 1
  fi
  mv "$2.part" "$2"
}
unzip_one() {  # zip member destination
  if command -v unzip >/dev/null 2>&1; then
    unzip -p "$1" "$2" > "$3"
    return
  fi
  local py
  py=$(command -v python3 || command -v python || command -v py) || { echo "error: no unzip or Python" >&2; exit 1; }
  "$py" -I -c "import sys, zipfile, shutil
with zipfile.ZipFile(sys.argv[1]) as z, z.open(sys.argv[2]) as src, open(sys.argv[3], 'wb') as dst:
    shutil.copyfileobj(src, dst)" "$1" "$2" "$3"
}

machine=$(uname -m)
case "$(uname -s)" in
  Linux*)
    os=linux; lib=librashader.so; built=liblibrashader_capi.so; features=runtime-vulkan
    case "$machine" in
      x86_64) host=x86_64-unknown-linux-gnu; rustup_sum=20a06e644b0d9bd2fbdbfd52d42540bdde820ea7df86e92e533c073da0cdd43c ;;
      aarch64|arm64) host=aarch64-unknown-linux-gnu; rustup_sum=e3853c5a252fca15252d07cb23a1bdd9377a8c6f3efa01531109281ae47f841c ;;
      *) echo "error: no pinned Rust toolchain for Linux $machine" >&2; exit 1 ;;
    esac ;;
  MINGW*|MSYS*|CYGWIN*)
    os=windows; lib=librashader.dll; built=librashader_capi.dll; features=runtime-vulkan,runtime-d3d12
    host=x86_64-pc-windows-msvc; rustup_sum=88d8258dcf6ae4f7a80c7d1088e1f36fa7025a1cfd1343731b4ee6f385121fc0
    release_zip=librashader-x86_64-windows-v$VERSION-optimized.zip
    release_sum=521fe0f364bfa705883f9e99fb1733a3a24f0f403bcc5591b6b78f6cff289183 ;;
  Darwin*)
    os=macos; lib=librashader.dylib
    case "$machine" in
      arm64) release_zip=librashader-aarch64-macos-v$VERSION-optimized.zip
             release_sum=49808004a4904f6a99e0231092dcfdfe52b7b61f68430a4c9f1e165749c4c90e ;;
      *) echo "error: no pinned librashader build for macOS $machine" >&2; exit 1 ;;
    esac ;;
  *) echo "error: unsupported system $(uname -s)" >&2; exit 1 ;;
esac

stamp="librashader $VERSION ($COMMIT) $os $machine"
if [ "$os" != macos ]; then stamp="$stamp, built by Rust $RUST with $features"; fi
if [ -f "$OUT/$lib" ] && [ "$(cat "$OUT/librashader.stamp" 2>/dev/null)" = "$stamp" ]; then
  echo "librashader: $(cat "$OUT/librashader.stamp")"
  echo "$OUT/$lib"
  exit 0
fi
rm -f "$OUT/$lib" "$OUT/librashader.stamp"
# The build's work files (about 1.5 GB) never stay behind, failed or not,
# so a CI cache of OUT_DIR stays small.
work=${HALBERD_LIBRASHADER_WORK:-$OUT/work}
if [ "$os" = windows ] && [ -z "${HALBERD_LIBRASHADER_WORK:-}" ]; then
  work=/tmp/halberd-librashader  # Git Bash: %TEMP%
  [ -n "${LOCALAPPDATA:-}" ] && work="$(cygpath -u "$LOCALAPPDATA")/Temp/halberd-librashader"
fi
[ "${HALBERD_LIBRASHADER_KEEP:-}" = 1 ] || trap 'rm -rf "$work"' EXIT

release_dll() {
  echo "== librashader: the release's $release_zip"
  fetch "$RELEASE_URL/$release_zip" "$OUT/release.zip" "$release_sum"
  unzip_one "$OUT/release.zip" "$lib" "$OUT/$lib"
  rm -f "$OUT/release.zip"
}

if [ "$os" = macos ]; then
  release_dll
  stamp="$stamp, the release's build"
else
  # The pinned source.
  src=$work/src
  if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$COMMIT" ]; then
    rm -rf "$src"
    echo "== librashader: clone $TAG"
    git clone -q --depth 1 --branch "$TAG" "$REPO" "$src"
    [ "$(git -C "$src" rev-parse HEAD)" = "$COMMIT" ] || { echo "error: $TAG is not $COMMIT" >&2; exit 1; }
  fi
  # The pinned toolchain.
  native() { if [ "$os" = windows ]; then cygpath -m "$1"; else echo "$1"; fi; }
  export RUSTUP_HOME CARGO_HOME
  RUSTUP_HOME=$(native "$work/rust/rustup")
  CARGO_HOME=$(native "$work/rust/cargo")
  exe=""; [ "$os" = windows ] && exe=.exe
  cargo=$work/rust/cargo/bin/cargo$exe
  if ! "$work/rust/cargo/bin/rustup$exe" run "$RUST-$host" rustc --version >/dev/null 2>&1; then
    echo "== librashader: Rust $RUST ($host)"
    mkdir -p "$work/rust"
    fetch "$RUSTUP_URL/$host/rustup-init$exe" "$work/rust/rustup-init$exe" "$rustup_sum"
    chmod +x "$work/rust/rustup-init$exe"
    "$work/rust/rustup-init$exe" -y -q --no-modify-path --profile minimal --default-host "$host" \
      --default-toolchain "$RUST-$host"
    rm -f "$work/rust/rustup-init$exe"
  fi
  if [ "$os" = linux ]; then
    # The C/C++ compiler for its native parts, which also links (as the
    # CMake build's: a container may have clang without cc).
    export CC CXX
    CC=${CC:-$(command -v cc || command -v clang || command -v gcc || echo cc)}
    CXX=${CXX:-$(command -v c++ || command -v clang++ || command -v g++ || echo c++)}
    export "CARGO_TARGET_$(echo "$host" | tr 'a-z-' 'A-Z_')_LINKER=$CC"
  fi
  if [ "$os" = windows ] && [ -n "${VCToolsInstallDir:-}" ]; then
    # In a Visual Studio developer environment (VCINSTALLDIR set) rustc runs
    # "link.exe" from PATH, where Git Bash has its own (coreutils) link.exe
    # first: name MSVC's.
    msvc_link="$(cygpath -u "$VCToolsInstallDir")/bin/Hostx64/x64/link.exe"
    if [ -f "$msvc_link" ]; then
      export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER
      CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=$(cygpath -w "$msvc_link")
    fi
  fi
  echo "== librashader: build $TAG ($features)"
  ok=1
  (cd "$src" && CARGO_TARGET_DIR=$(native "$work/target") CARGO_PROFILE_RELEASE_STRIP=symbols \
     RUSTUP_TOOLCHAIN="$RUST-$host" "$cargo" build --locked --release -p librashader-capi \
     --no-default-features --features "$features") || ok=0
  if [ $ok = 1 ]; then
    cp "$work/target/release/$built" "$OUT/$lib"
  elif [ "$os" = windows ]; then
    echo "warning: librashader did not build; using the release's DLL, which also needs D3DX9_43.dll" >&2
    release_dll
    stamp="$stamp (failed: the release's build)"
  else
    echo "error: librashader did not build" >&2
    exit 1
  fi
fi
echo "$stamp" > "$OUT/librashader.stamp"
echo "librashader: $stamp"
echo "$OUT/$lib"
