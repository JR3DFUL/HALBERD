#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The release workflow's own steps (.github/workflows/release.yml).

  recomp/tools/release.py check TAG
      TAG must be "v" + kVersion (recomp/src/halberd.hpp), and
      docs/releases/TAG.md (the release notes) must exist.

  recomp/tools/release.py files TAG ARTIFACTS OUT
      ARTIFACTS holds the CI artifacts as actions/download-artifact puts
      them (one folder per artifact): HALBERD-Windows-x64/ (the unpacked
      folder), HALBERD-Linux-x64/ (.tar.xz and .AppImage) and
      HALBERD-macOS-arm64/ (.zip). Writes into OUT the four release files
          HALBERD-TAG-Windows-x64.zip       (the folder zipped, files at the top)
          HALBERD-TAG-Linux-x64.tar.xz
          HALBERD-TAG-Linux-x64.AppImage
          HALBERD-TAG-macOS-arm64.zip
      and checks each: recomplauncher.json at its top (the AppImage's
      root), byte-identical to recomp/dist/recomplauncher.json, and no ROM
      (.z64, .v64, .n64) inside. The AppImage is listed with unsquashfs
      (squashfs-tools), never run.
"""
import shutil
import struct
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
MANIFEST = ROOT / "recomp" / "dist" / "recomplauncher.json"
ROM_SUFFIXES = (".z64", ".v64", ".n64")


def die(msg):
    print("::error::release: " + msg, flush=True)
    sys.exit(1)


def kversion():
    text = (ROOT / "recomp" / "src" / "halberd.hpp").read_text(encoding="utf-8")
    for line in text.splitlines():
        if "kVersion = \"" in line:
            return line.split("kVersion = \"", 1)[1].split("\"", 1)[0]
    die("no kVersion in recomp/src/halberd.hpp")


def check(tag):
    ver = kversion()
    if tag != "v" + ver:
        die("the tag %s is not v%s, the version in recomp/src/halberd.hpp (kVersion)" % (tag, ver))
    notes = ROOT / "docs" / "releases" / (tag + ".md")
    if not notes.is_file():
        die("no release notes: docs/releases/%s.md" % tag)
    print("release: %s matches kVersion %s; notes in %s" % (tag, ver, notes.relative_to(ROOT)))


def appimage_offset(path):
    """Where the squashfs payload starts: the end of the runtime's ELF image."""
    with open(path, "rb") as f:
        h = f.read(64)
    if h[:4] != b"\x7fELF" or h[8:11] != b"AI\x02":
        die("%s is not a type-2 AppImage" % path.name)
    shoff, = struct.unpack_from("<Q", h, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", h, 0x3A)
    return shoff + shentsize * shnum


def contents(path):
    """(names of every member, bytes of the top-level recomplauncher.json or None)."""
    name = path.name
    if name.endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            names = z.namelist()
            top = "recomplauncher.json" in names
            return names, z.read("recomplauncher.json") if top else None
    if name.endswith(".tar.xz"):
        with tarfile.open(path, "r:xz") as t:
            names = [m.name for m in t.getmembers()]
            for m in t.getmembers():
                if m.name in ("recomplauncher.json", "./recomplauncher.json") and m.isfile():
                    return names, t.extractfile(m).read()
            return names, None
    if name.endswith(".AppImage"):
        off = str(appimage_offset(path))
        listing = subprocess.run(["unsquashfs", "-o", off, "-l", str(path)],
                                 capture_output=True, text=True, check=True).stdout
        root = "squashfs-root/"  # unsquashfs's default destination, in front of every path
        names = [l[len(root):] for l in listing.splitlines() if l.startswith(root)]
        data = None
        if "recomplauncher.json" in names:
            data = subprocess.run(["unsquashfs", "-o", off, "-cat", str(path), "recomplauncher.json"],
                                  capture_output=True, check=True).stdout
        return names, data
    die("unknown kind of file: %s" % name)


def files(tag, artifacts, out):
    artifacts, out = Path(artifacts), Path(out)
    out.mkdir(parents=True, exist_ok=True)
    made = []

    win = artifacts / "HALBERD-Windows-x64"
    if not (win / "halberd-recomp.exe").is_file():
        die("no halberd-recomp.exe in %s" % win)
    target = out / ("HALBERD-%s-Windows-x64.zip" % tag)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(win.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(win).as_posix())
    made.append(target)

    for folder, fname in (("HALBERD-Linux-x64", "HALBERD-%s-Linux-x64.tar.xz"),
                          ("HALBERD-Linux-x64", "HALBERD-%s-Linux-x64.AppImage"),
                          ("HALBERD-macOS-arm64", "HALBERD-%s-macOS-arm64.zip")):
        src = artifacts / folder / (fname % tag)
        if not src.is_file():
            have = sorted(p.name for p in (artifacts / folder).glob("*")) if (artifacts / folder).is_dir() else []
            die("no %s in the %s artifact (it has: %s)" % (src.name, folder, ", ".join(have) or "nothing"))
        target = out / src.name
        shutil.copyfile(src, target)
        if target.suffix == ".AppImage":
            target.chmod(0o755)
        made.append(target)

    manifest = MANIFEST.read_bytes()
    for f in made:
        names, data = contents(f)
        if data is None:
            die("%s has no recomplauncher.json at its top" % f.name)
        if data != manifest:
            die("%s's recomplauncher.json is not recomp/dist/recomplauncher.json" % f.name)
        roms = [n for n in names if n.lower().endswith(ROM_SUFFIXES)]
        if roms:
            die("%s holds a ROM: %s" % (f.name, ", ".join(roms)))
        print("release: %s (%.1f MB, %d entries): recomplauncher.json at the top, no ROM"
              % (f.name, f.stat().st_size / 1e6, len(names)))


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "check":
        check(sys.argv[2])
    elif len(sys.argv) == 5 and sys.argv[1] == "files":
        files(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
