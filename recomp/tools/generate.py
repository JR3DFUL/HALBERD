#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate HALBERD's game code from your Kirby 64 ROM.

  recomp/tools/generate.py [ROM]           game code + audio microcode
  recomp/tools/generate.py --check         check the committed inputs (no ROM)

Needs only the ROM (US, sha1 6cea2d46...; .z64, .v64 or .n64 byte order),
Python 3, CMake and a C++ compiler -- the same on Linux, Windows and macOS.
With no ROM argument it uses $KIRBY_ROM, else baserom.us.z64 in the HALBERD
folder.

1. checks the ROM (converted to .z64 byte order in memory if needed);
2. builds N64Recomp and RSPRecomp from third_party/N64Recomp if they are
   not built yet (unmodified; fetched by recomp/deps.sh);
3. runs N64Recomp with recomp/kirby64.toml, which reads the committed
   symbol file recomp/symbols/kirby.us.syms.toml and the ROM, into
   recomp/RecompiledFuncs/;
4. runs RSPRecomp on the audio microcode (recomp/rsp/aspMain.toml) into
   recomp/rsp/generated/aspMain.cpp.

Files whose content did not change are left untouched, so a rebuild after
regenerating only recompiles what changed. Everything generated derives from
the ROM: it is gitignored and must never be committed.

Options: --check, --skip-rsp, --rsp-only, --n64recomp PATH, --rsprecomp PATH
(also $N64RECOMP / $RSPRECOMP).
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

EXPECTED_SHA1 = "6cea2d46b929a3bb347b060a77fccc83526fb855"

RECOMP = Path(__file__).resolve().parent.parent
HALBERD = RECOMP.parent
CONFIG = RECOMP / "kirby64.toml"
SYMS = RECOMP / "symbols" / "kirby.us.syms.toml"
GEN = RECOMP / "gen"
OUT = RECOMP / "RecompiledFuncs"
RSP_CONFIG = RECOMP / "rsp" / "aspMain.toml"
RSP_OUT = RECOMP / "rsp" / "generated"
N64R_SRC = HALBERD / "third_party" / "N64Recomp"
EXE = ".exe" if os.name == "nt" else ""


def die(msg):
    sys.exit("generate: " + msg)


def say(msg):
    print("generate: " + msg, flush=True)


# ------------------------------------------------------------------ inputs

def read_rom(path):
    """The ROM as .z64 (big-endian) bytes, whatever byte order the file has."""
    try:
        data = Path(path).read_bytes()
    except OSError as e:
        die("cannot read the ROM %s: %s" % (path, e.strerror))
    head = data[:4]
    if head == b"\x80\x37\x12\x40":
        rom = data
    elif head == b"\x37\x80\x40\x12":  # .v64: 16-bit byte-swapped
        b = bytearray(data)
        b[0::2], b[1::2] = data[1::2], data[0::2]
        rom = bytes(b)
    elif head == b"\x40\x12\x37\x80":  # .n64: 32-bit little-endian
        b = bytearray(data)
        for i in range(4):
            b[i::4] = data[3 - i::4]
        rom = bytes(b)
    else:
        die("%s is not an N64 ROM" % path)
    sha1 = hashlib.sha1(rom).hexdigest()
    if sha1 != EXPECTED_SHA1:
        die("%s has sha1 %s; HALBERD needs Kirby 64: The Crystal Shards (US), sha1 %s"
            % (path, sha1, EXPECTED_SHA1))
    return rom


def find_rom(arg):
    if arg:
        return Path(arg)
    env = os.environ.get("KIRBY_ROM")
    if env:
        return Path(env)
    for cand in (HALBERD / "baserom.us.z64", RECOMP / "baserom.us.z64"):
        if cand.exists():
            return cand
    die("no ROM given: pass its path, set KIRBY_ROM, or put it in the HALBERD folder as baserom.us.z64")


def symbol_sections():
    """[(name, rom, vram, size)] of the symbol file's sections."""
    text = SYMS.read_text(encoding="utf-8")
    out = []
    for m in re.finditer(r'\[\[section\]\]\s*name = "([^"]+)"\s*rom = (0x[0-9A-Fa-f]+)\s*'
                         r'vram = (0x[0-9A-Fa-f]+)\s*size = (0x[0-9A-Fa-f]+)', text):
        out.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), int(m.group(4), 16)))
    return out


def check_inputs():
    """The overlay table the dma_overlay_load hook registers must equal the
    symbol file's .ovl1 .. .ovl20 sections."""
    if not SYMS.exists():
        die("missing %s" % SYMS)
    sections = symbol_sections()
    ovls = sorted((s for s in sections if re.fullmatch(r"\.ovl\d+", s[0])), key=lambda s: int(s[0][4:]))
    want = [(rom, rom + size, vram) for _, rom, vram, size in ovls]
    m = re.search(r"kovl_all\[\]\[3\] = \{ (.*?) \};", CONFIG.read_text(encoding="utf-8"))
    if not m:
        die("no kovl_all table in %s" % CONFIG)
    have = [tuple(int(x, 16) for x in row)
            for row in re.findall(r"\{(0x[0-9A-Fa-f]+), (0x[0-9A-Fa-f]+), (0x[0-9A-Fa-f]+)\}", m.group(1))]
    if have != want or len(want) != 20:
        die("kovl_all in %s does not match the overlay sections of %s" % (CONFIG.name, SYMS.name))
    nfuncs = SYMS.read_text(encoding="utf-8").count("size = 0x") - len(sections)
    say("inputs OK: %d sections, %d functions, overlay table matches" % (len(sections), nfuncs))


# ------------------------------------------------------------------ tools

def tool_path(name, override):
    if override:
        p = Path(override)
        if not p.exists():
            die("%s not found at %s" % (name, p))
        return p
    for cand in (N64R_SRC / "build" / (name + EXE), N64R_SRC / "build" / "Release" / (name + EXE)):
        if cand.exists():
            return cand
    if not (N64R_SRC / "CMakeLists.txt").exists():
        die("no %s: run recomp/deps.sh first (it fetches third_party/N64Recomp)" % N64R_SRC)
    say("building %s (once)" % name)
    build = N64R_SRC / "build"
    subprocess.run(["cmake", "-S", str(N64R_SRC), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release"], check=True)
    subprocess.run(["cmake", "--build", str(build), "--config", "Release", "--target", name], check=True)
    for cand in (build / (name + EXE), build / "Release" / (name + EXE)):
        if cand.exists():
            return cand
    die("built %s but cannot find the binary under %s" % (name, build))


def toml_path(p):
    # Forward slashes: a backslash would be an escape in a TOML string.
    return Path(p).resolve().as_posix()


def set_key(text, key, value, path):
    text, n = re.subn(r'^%s\s*=.*$' % re.escape(key), lambda _: '%s = "%s"' % (key, value), text,
                      count=1, flags=re.M)
    if n != 1:
        die("no %s line in %s" % (key, path))
    return text


def sync(new_dir, dst_dir, names):
    """Copy new_dir's files into dst_dir where their content differs; remove
    dst files matching `names` that new_dir no longer has."""
    dst_dir.mkdir(parents=True, exist_ok=True)
    changed = 0
    fresh = {p.name for p in new_dir.iterdir()}
    for name in sorted(fresh):
        src, dst = new_dir / name, dst_dir / name
        if not dst.exists() or dst.read_bytes() != src.read_bytes():
            shutil.copyfile(src, dst)
            changed += 1
    for p in dst_dir.iterdir():
        if p.name not in fresh and names.match(p.name):
            p.unlink()
            changed += 1
    shutil.rmtree(new_dir)
    return changed


# ------------------------------------------------------------------ steps

def run_n64recomp(rom_path, n64recomp):
    GEN.mkdir(exist_ok=True)
    staging = GEN / "RecompiledFuncs.new"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir()
    cfg = CONFIG.read_text(encoding="utf-8")
    cfg = set_key(cfg, "symbols_file_path", toml_path(SYMS), CONFIG)
    cfg = set_key(cfg, "rom_file_path", toml_path(rom_path), CONFIG)
    cfg = set_key(cfg, "output_func_path", toml_path(staging), CONFIG)
    gen_cfg = GEN / "kirby64.toml"
    gen_cfg.write_text(cfg, encoding="utf-8")
    say("N64Recomp -> %s" % OUT)
    with open(GEN / "n64recomp.log", "w") as log, open(GEN / "n64recomp.err", "w") as err:
        rc = subprocess.run([str(n64recomp), str(gen_cfg)], stdout=log, stderr=err).returncode
    if rc != 0:
        sys.stderr.write((GEN / "n64recomp.err").read_text(errors="replace")[-3000:])
        die("N64Recomp failed (logs in %s)" % GEN)
    for f in ("funcs.h", "lookup.cpp", "recomp_overlays.inl"):
        if not (staging / f).exists() or (staging / f).stat().st_size == 0:
            die("N64Recomp did not write %s" % f)
    report = subprocess.run([sys.executable, str(RECOMP / "tools" / "kirby64_recomp_report.py"),
                             str(staging), str(GEN)], capture_output=True, text=True)
    (GEN / "report.txt").write_text(report.stdout)
    if report.returncode != 0:
        sys.stderr.write(report.stdout[-3000:] + report.stderr[-3000:])
        die("the generated code failed its checks (%s)" % (GEN / "report.txt"))
    nfiles = sum(1 for _ in staging.iterdir())
    changed = sync(staging, OUT, re.compile(r"^(funcs.*\.c|funcs\.h|lookup\.cpp|recomp_overlays\.inl)$"))
    say("game code: %d files, %d changed" % (nfiles, changed))


def run_rsprecomp(rom, rom_path, rsprecomp):
    cfg = RSP_CONFIG.read_text(encoding="utf-8")

    def num(key):
        return int(re.search(r"^%s\s*=\s*(0x[0-9A-Fa-f]+|\d+)" % key, cfg, re.M).group(1), 0)
    text_off, text_size, text_addr = num("text_offset"), num("text_size"), num("text_address")
    listed = [int(x, 16) for x in re.findall(
        r"0x[0-9A-Fa-f]+", re.search(r"extra_indirect_branch_targets\s*=\s*\[(.*?)\]", cfg, re.S).group(1))]
    # The jump table: 16 halfwords at the start of the ucode data (ROM
    # 0x42940). The RSP PC is 12 bits, so each entry runs at (entry | 0x1000);
    # entries that land below the text (0 -> 0x1000) are unused commands.
    lo, hi = text_addr & 0xFFFF, (text_addr & 0xFFFF) + text_size
    table = struct.unpack(">16H", rom[0x42940:0x42940 + 32])
    found = [t | 0x1000 for t in table if lo <= (t | 0x1000) < hi and t % 4 == 0]
    if found != listed:
        die("audio microcode jump table in the ROM %s != aspMain.toml %s"
            % ([hex(x) for x in found], [hex(x) for x in listed]))
    staging = GEN / "rsp.new"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    cfg = set_key(cfg, "rom_file_path", toml_path(rom_path), RSP_CONFIG)
    cfg = set_key(cfg, "output_file_path", toml_path(staging / "aspMain.cpp"), RSP_CONFIG)
    gen_cfg = GEN / "aspMain.toml"
    gen_cfg.write_text(cfg, encoding="utf-8")
    say("RSPRecomp -> %s" % (RSP_OUT / "aspMain.cpp"))
    rc = subprocess.run([str(rsprecomp), str(gen_cfg)], capture_output=True, text=True)
    if rc.returncode != 0 or not (staging / "aspMain.cpp").exists():
        sys.stderr.write(rc.stdout[-2000:] + rc.stderr[-2000:])
        die("RSPRecomp failed")
    changed = sync(staging, RSP_OUT, re.compile(r"^aspMain\.cpp$"))
    say("audio microcode: %d files changed" % changed)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("rom", nargs="?")
    ap.add_argument("--check", action="store_true", help="check the committed inputs only (no ROM)")
    ap.add_argument("--skip-rsp", action="store_true", help="game code only")
    ap.add_argument("--rsp-only", action="store_true", help="audio microcode only")
    ap.add_argument("--n64recomp", default=os.environ.get("N64RECOMP"))
    ap.add_argument("--rsprecomp", default=os.environ.get("RSPRECOMP"))
    a = ap.parse_args()

    check_inputs()
    if a.check:
        return
    rom_path = find_rom(a.rom)
    rom = read_rom(rom_path)
    say("ROM %s OK" % rom_path)
    GEN.mkdir(exist_ok=True)
    if Path(rom_path).read_bytes()[:4] != rom[:4]:
        # N64Recomp and RSPRecomp read the file as .z64: give them a converted copy.
        rom_path = GEN / "rom.z64"
        rom_path.write_bytes(rom)
    try:
        if not a.rsp_only:
            run_n64recomp(rom_path, tool_path("N64Recomp", a.n64recomp))
        if not a.skip_rsp:
            run_rsprecomp(rom, rom_path, tool_path("RSPRecomp", a.rsprecomp))
    finally:
        if rom_path == GEN / "rom.z64":
            rom_path.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
