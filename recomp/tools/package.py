#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package a built halberd-recomp as a portable download for this system.

  recomp/tools/package.py --build-dir recomp/build [--out DIR] [--appimage]

Writes, into --out (default recomp/gen/dist):
  Windows  HALBERD-v<ver>-Windows-x64.zip       halberd-recomp.exe + DLLs
  Linux    HALBERD-v<ver>-Linux-x64.tar.xz      halberd-recomp + lib/libSDL2
           HALBERD-v<ver>-Linux-x64.AppImage    (--appimage) the same folder
  macOS    HALBERD-v<ver>-macOS-arm64.zip       HALBERD.app
each with recomplauncher.json (RecompLauncher's manifest), README.txt,
COPYING and licenses/ at the top, and the shipped shader presets in
filters/ (macOS: in the app's Resources/), with librashader (which runs
them) when the build has it (tools/librashader.sh, -DHALBERD_LIBRASHADER):
lib/ on Linux, next to the .exe on Windows, the app's Frameworks/ on macOS.
Nothing is installed and nothing needs administrator rights; the player's
ROM is never part of it.

The package holds the program only. The game code is built on the
player's machine from the player's own ROM (the game-code module,
halberd-game.dll/.so/.dylib), so it is never packaged: a module in the build
directory is left out, and so is anything else generated from a ROM.

The AppImage (Linux, --appimage) packs the tarball's folder plus AppRun, the
.desktop file and the icon, recomplauncher.json at its root. It is built
without appimagetool: mksquashfs (squashfs-tools) makes the payload, which
is appended to AppImage's type-2 runtime, a pinned file checked by SHA-256
(downloaded with curl unless --appimage-runtime names a copy). The runtime
is only copied, never run.
"""
import argparse
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

RECOMP = Path(__file__).resolve().parent.parent
DIST = RECOMP / "dist"
FILTERS = RECOMP / "filters"
MODS = RECOMP / "mods"
CHEATS = RECOMP / "cheats"

# AppImage's type-2 runtime (MIT; squashfuse with zlib and zstd), release
# 20251108 of github.com/AppImage/type2-runtime.
APPIMAGE_RUNTIME_URL = "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
APPIMAGE_RUNTIME_SHA256 = "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"

# The AppImage's AppRun. halberd-recomp finds the SDL2 in lib/ through its
# $ORIGIN/lib run path, so nothing is put on LD_LIBRARY_PATH (which would
# reach every program it starts). Also how RecompLauncher starts the
# unpacked folder (no APPIMAGE set).
APPRUN = """#!/bin/sh
# HALBERD: starts the program in this folder (an AppImage's mount, or the
# folder it was unpacked to), with the arguments given.
here=$(dirname "$(readlink -f "$0")")
exec "$here/halberd-recomp" "$@"
"""


def die(msg):
    sys.exit("package: " + msg)


def say(msg):
    print("package: " + msg, flush=True)


def system():
    if sys.platform.startswith("win"):
        return "Windows"
    if sys.platform == "darwin":
        return "macOS"
    if sys.platform.startswith("linux"):
        return "Linux"
    die("unsupported system %s" % sys.platform)


def arch():
    m = platform.machine().lower()
    return {"amd64": "x64", "x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}.get(m, m)


def version():
    text = (RECOMP / "src" / "halberd.hpp").read_text(encoding="utf-8")
    return re.search(r'kVersion = "([^"]+)"', text).group(1)


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def common_files(stage, build_dir):
    """README, COPYING, licences (from `cmake --install`) and the manifest."""
    with tempfile.TemporaryDirectory() as tmp:
        run(["cmake", "--install", str(build_dir), "--prefix", tmp], stdout=subprocess.DEVNULL)
        doc = Path(tmp) / "share" / "doc" / "halberd-recomp"
        shutil.copyfile(doc / "COPYING", stage / "COPYING")
        shutil.copytree(doc / "licenses", stage / "licenses")
        if system() == "Windows":
            for dll in (Path(tmp) / "bin").glob("*.dll"):
                shutil.copyfile(dll, stage / dll.name)
    shutil.copyfile(DIST / "README.txt", stage / "README.txt")
    # RecompLauncher's manifest, the same for every system (start.program
    # lists each system's program; the launcher runs the one that is there).
    shutil.copyfile(DIST / "recomplauncher.json", stage / "recomplauncher.json")


def linux_libs(binary):
    """Paths of the libraries to bundle (SDL2), from ldd."""
    out = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True).stdout
    libs = []
    for line in out.splitlines():
        m = re.match(r"\s*(libSDL2-2\.0\.so\.0) => (\S+)", line)
        if m:
            libs.append((m.group(1), Path(m.group(2)).resolve()))
    if not libs:
        die("the binary does not link libSDL2-2.0.so.0 (ldd)")
    return libs


def macos_bundle(stage, binary):
    """HALBERD.app with the non-system dylibs it needs in Frameworks/."""
    app = stage / "HALBERD.app" / "Contents"
    (app / "MacOS").mkdir(parents=True)
    (app / "Frameworks").mkdir()
    (app / "Resources").mkdir()
    exe = app / "MacOS" / "halberd-recomp"
    shutil.copyfile(binary, exe)
    exe.chmod(0o755)
    shutil.copytree(FILTERS, app / "Resources" / "filters")
    shutil.copytree(MODS, app / "Resources" / "mods", ignore=shutil.ignore_patterns("src"))
    shutil.copytree(CHEATS, app / "Resources" / "cheats")
    # librashader is loaded at run time (src/shader_filters.cpp), not linked.
    librashader = binary.parent / "librashader.dylib"
    if librashader.exists():
        dst = app / "Frameworks" / "librashader.dylib"
        shutil.copyfile(librashader, dst)
        dst.chmod(0o755)
    (app / "Info.plist").write_text("""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>HALBERD</string>
  <key>CFBundleDisplayName</key><string>Kirby 64 (HALBERD)</string>
  <key>CFBundleIdentifier</key><string>io.github.jr3dful.halberd</string>
  <key>CFBundleExecutable</key><string>halberd-recomp</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>%s</string>
  <key>CFBundleVersion</key><string>%s</string>
  <key>LSMinimumSystemVersion</key><string>13.0</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
""" % (version(), version()), encoding="utf-8")

    def deps(path):
        out = subprocess.run(["otool", "-L", str(path)], capture_output=True, text=True, check=True).stdout
        return [l.split()[0] for l in out.splitlines()[1:] if l.strip()]

    def bundled(name):
        return not (name.startswith("/usr/lib/") or name.startswith("/System/") or name.startswith("@"))

    # Copy every non-system dylib reachable from the executable.
    todo, copied = [exe], {}
    while todo:
        cur = todo.pop()
        for dep in deps(cur):
            if not bundled(dep) or dep in copied:
                continue
            src = Path(dep).resolve()
            dst = app / "Frameworks" / Path(dep).name
            shutil.copyfile(src, dst)
            dst.chmod(0o755)
            copied[dep] = dst
            todo.append(dst)
    # Homebrew's SDL2 is sdl2-compat, which loads SDL3 at run time instead of
    # linking it, first as "@loader_path/libSDL3.dylib" -- i.e. next to
    # itself in Frameworks/, under exactly that name. Without it, it shows an
    # error dialog and waits.
    if any(n.startswith("libSDL2") for n in (p.name for p in copied.values())):
        dirs = {Path(d).parent for d in copied} | {Path("/opt/homebrew/lib"), Path("/usr/local/lib")}
        sdl3 = next((d / n for d in sorted(dirs) for n in ("libSDL3.dylib", "libSDL3.0.dylib")
                     if (d / n).exists()), None)
        if sdl3 is None:
            die("SDL2 is sdl2-compat but no libSDL3.dylib was found to bundle with it")
        dst = app / "Frameworks" / "libSDL3.dylib"
        shutil.copyfile(sdl3.resolve(), dst)
        dst.chmod(0o755)
        copied[str(sdl3)] = dst
    # Point every reference at Frameworks/ and re-sign (ad hoc): arm64
    # refuses to run modified code without a signature.
    names = sorted(p.name for p in copied.values())
    if librashader.exists():
        names.append("librashader.dylib")
    for f in [exe] + list(copied.values()):
        for dep in deps(f):
            if dep in copied:
                run(["install_name_tool", "-change", dep, "@rpath/" + Path(dep).name, str(f)])
        if f != exe:
            run(["install_name_tool", "-id", "@rpath/" + f.name, str(f)])
    # Run paths into the build machine's library folders (CMake adds them
    # for Homebrew's SDL2, and Homebrew's dylibs carry their own) come before
    # Frameworks/ and would pick those copies wherever they exist: drop every
    # absolute one, so @rpath only ever means Frameworks/.
    def rpaths(path):
        out = subprocess.run(["otool", "-l", str(path)], capture_output=True, text=True, check=True).stdout
        return re.findall(r"cmd LC_RPATH\n\s*cmdsize \d+\n\s*path (.+?) \(offset \d+\)", out)

    for f in [exe] + list(copied.values()):
        for rp in rpaths(f):
            if not rp.startswith("@"):
                run(["install_name_tool", "-delete_rpath", rp, str(f)])
    if "@executable_path/../Frameworks" not in rpaths(exe):
        run(["install_name_tool", "-add_rpath", "@executable_path/../Frameworks", str(exe)])
    run(["codesign", "--force", "--deep", "--sign", "-", str(stage / "HALBERD.app")])
    return names


def appimage_runtime(path):
    """The pinned type-2 runtime's bytes: from `path`, or downloaded."""
    if path:
        data = Path(path).read_bytes()
    else:
        with tempfile.TemporaryDirectory() as tmp:
            dl = Path(tmp) / "runtime"
            run(["curl", "-fsSL", "--retry", "3", "-o", str(dl), APPIMAGE_RUNTIME_URL])
            data = dl.read_bytes()
    if hashlib.sha256(data).hexdigest() != APPIMAGE_RUNTIME_SHA256:
        die("the AppImage runtime does not match its pinned SHA-256 (%s)" % APPIMAGE_RUNTIME_URL)
    # The payload starts where the runtime's ELF image ends (its section
    # header table is last): the end of the file.
    shoff = int.from_bytes(data[0x28:0x30], "little")
    shentsize = int.from_bytes(data[0x3A:0x3C], "little")
    shnum = int.from_bytes(data[0x3C:0x3E], "little")
    if data[:4] != b"\x7fELF" or data[8:11] != b"AI\x02" or shoff + shentsize * shnum != len(data):
        die("the AppImage runtime is not a type-2 runtime ending at its section headers")
    return data


def build_appimage(stage, out, name, runtime):
    work = Path(tempfile.mkdtemp())
    appdir = work / "HALBERD.AppDir"
    shutil.copytree(stage, appdir, symlinks=True)
    apprun = appdir / "AppRun"
    apprun.write_text(APPRUN, encoding="utf-8")
    apprun.chmod(0o755)
    shutil.copyfile(DIST / "halberd-recomp.desktop", appdir / "halberd-recomp.desktop")
    shutil.copyfile(DIST / "halberd-recomp.png", appdir / "halberd-recomp.png")
    (appdir / ".DirIcon").symlink_to("halberd-recomp.png")
    payload = work / "payload.squashfs"
    run(["mksquashfs", str(appdir), str(payload), "-root-owned", "-noappend", "-no-xattrs",
         "-comp", "zstd", "-no-progress"], stdout=subprocess.DEVNULL)
    target = out / (name + ".AppImage")
    with open(target, "wb") as f:
        f.write(runtime)
        with open(payload, "rb") as p:
            shutil.copyfileobj(p, f)
    target.chmod(0o755)
    shutil.rmtree(work)
    return target


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--out", default=str(RECOMP / "gen" / "dist"))
    ap.add_argument("--appimage", action="store_true",
                    help="Linux: also an AppImage of the same folder (needs mksquashfs, and curl for the runtime)")
    ap.add_argument("--appimage-runtime", default=os.environ.get("APPIMAGE_RUNTIME"),
                    help="a copy of the pinned AppImage runtime file (otherwise downloaded)")
    a = ap.parse_args()
    if a.appimage and system() != "Linux":
        die("--appimage is for Linux")
    if a.appimage and shutil.which("mksquashfs") is None:
        die("--appimage needs mksquashfs (squashfs-tools)")

    build_dir = Path(a.build_dir).resolve()
    sysname = system()
    exe_name = "halberd-recomp.exe" if sysname == "Windows" else "halberd-recomp"
    binary = build_dir / exe_name
    if not binary.exists():
        die("no %s in %s" % (exe_name, build_dir))

    name = "HALBERD-v%s-%s-%s" % (version(), sysname, arch())
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    stage = out / name
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir()

    if sysname == "macOS":
        libs = macos_bundle(stage, binary)
        common_files(stage, build_dir)
    else:
        shutil.copyfile(binary, stage / exe_name)
        (stage / exe_name).chmod(0o755)
        libs = []
        if sysname == "Linux":
            (stage / "lib").mkdir()
            for soname, path in linux_libs(binary):
                shutil.copyfile(path, stage / "lib" / soname)
                libs.append(soname)
            # librashader is loaded at run time (src/shader_filters.cpp), not linked.
            librashader = build_dir / "librashader.so"
            if librashader.exists():
                shutil.copyfile(librashader, stage / "lib" / "librashader.so")
                libs.append("librashader.so")
        common_files(stage, build_dir)
        shutil.copytree(FILTERS, stage / "filters")
        shutil.copytree(MODS, stage / "mods", ignore=shutil.ignore_patterns("src"))
        shutil.copytree(CHEATS, stage / "cheats")
        if sysname == "Windows" and (stage / "librashader.dll").exists():
            libs.append("librashader.dll")
    if libs:
        say("bundled: %s" % ", ".join(libs))
    # Nothing generated from a ROM may ship.
    for p in stage.rglob("*"):
        if p.name.startswith("halberd-game") or p.suffix.lower() in (".z64", ".n64", ".v64"):
            die("refusing to package %s: game code and ROMs are never part of a release" % p)

    made = []
    if sysname == "Linux":
        target = out / (name + ".tar.xz")
        with tarfile.open(target, "w:xz") as tar:
            for p in sorted(stage.iterdir()):
                tar.add(p, arcname=p.name)
        made.append(target)
        if a.appimage:
            made.append(build_appimage(stage, out, name, appimage_runtime(a.appimage_runtime)))
    elif sysname == "macOS":
        target = out / (name + ".zip")
        target.unlink(missing_ok=True)
        run(["ditto", "-c", "-k", "--sequesterRsrc", str(stage), str(target)])
        made.append(target)
    else:
        target = out / (name + ".zip")
        with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
            for p in sorted(stage.rglob("*")):
                z.write(p, p.relative_to(stage).as_posix())
        made.append(target)
    for m in made:
        say("wrote %s (%.1f MB)" % (m, m.stat().st_size / 1e6))
    say("folder: %s" % stage)


if __name__ == "__main__":
    main()
