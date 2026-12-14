#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a Kirby 64 (US) EEPROM save image for halberd-recomp.

    make_save.py OUT.bin                       # file 1 complete (100%), 2-3 empty
    make_save.py OUT.bin --complete 3          # file 3 complete
    make_save.py OUT.bin --new 1 --complete 2  # file 1 freshly started, 2 complete
    make_save.py OUT.bin --progress 1:4:2      # file 1 reached world 4, stage 2

halberd-recomp keeps the save at <data-dir>/saves/kirby64.n64.us.1.0.bin
(2048 bytes: the 16 Kbit EEPROM, byte for byte as the cartridge holds it,
big-endian). Close the game before replacing it; an existing file is not
overwritten unless --force is given.

Everything here is generated from the save FORMAT, as the decomp
(kirby64_decomp, src/ovl1/save_file.c and its asm/nonmatchings) reads and
writes it. No bytes are taken from any save or ROM:

  EEPROM byte 0x000  header, 16 bytes: u32 head[3], u32 checksum
                     head[1] = last file used, head[2] = files in use
  EEPROM 0x010/0x068/0x0C0  files 1-3, 0x58 bytes each (blocks 2, 13, 24)
  EEPROM 0x410/0x468/0x4C0  backup copies (blocks 130, 141, 152, D_800D5150)
  EEPROM 0x118      0xA0-byte block the game initialises itself when its
                    checksum is wrong (func_800B9104); left zeroed here, as on
                    a fresh cartridge
  checksum = 0x97538642 + sum of the u32 words before it (mod 2^32)
  empty file = every word 0x99999999 (func_800B8E00)

A "complete" file is exactly what the game's own debug completion,
saveForceCompleteFile (asm/nonmatchings/ovl1/save_file/saveForceCompleteFile.s),
leaves: init_save_file_maybe, then world 8 stage 1 (all seven planets
cleared), every cutscene watched (0xFFFFFFFF), all 66 crystal shards, the
planet flags, enemy cards 0-83, then saveVerify (which computes 100%) and the
checksum. The game re-runs saveVerify on every file with a valid checksum
whenever the file select loads the save, and rewrites any block that
differs; a complete file written by this tool comes through that unchanged.
(Empty files do not: saveVerify also runs on an erased file and rewrites a
few of its bytes -- harmless, the file still reads as empty since its stage
word stays 0x99999999. Real cartridges do the same.)
"""

import argparse
import os
import struct
import sys

CHECKSUM_MAGIC = 0x97538642
INIT_MAGIC = 0x99999999
EEPROM_SIZE = 2048
FILE_SIZE = 0x58
FILE_OFFSETS = (0x010, 0x068, 0x0C0)       # blocks 2, 13, 24
BACKUP_OFFSETS = (0x410, 0x468, 0x4C0)     # blocks 130, 141, 152
STAGES_PER_WORLD = (4, 5, 5, 5, 5, 4, 1)   # D_800BE560
# D_800BE5A8: percent for each planet flag (data34[0..5]).
PLANET_PERCENT = (6, 6, 6, 6, 7, 1)

# File layout (src/ovl1/save_file.h, struct File).
O_WORLD, O_LEVEL, O_DATA8, O_CUTSCENES = 0x00, 0x04, 0x08, 0x0C
O_PERCENT, O_SOUND, O_HUD, O_DATA13 = 0x10, 0x11, 0x12, 0x13
O_DATA14 = 0x14                             # data14..data17 at 0x14..0x17
O_HOP, O_BUMPER, O_CHECKER = 0x18, 0x1A, 0x1C
O_CARDS, N_CARD_BYTES = 0x1E, 22            # 2 bits per enemy card
O_FLAGS = 0x34                              # data34[8]: planet flags
O_SHARDS = 0x3C                             # u8 [6 worlds][4 stages], bits 0-2
O_CHECKSUM = 0x54


def u32(buf, off):
    return struct.unpack_from(">I", buf, off)[0]


def put_u32(buf, off, v):
    struct.pack_into(">I", buf, off, v & 0xFFFFFFFF)


def put_u16(buf, off, v):
    struct.pack_into(">H", buf, off, v & 0xFFFF)


def checksum(buf, start, nwords):
    s = CHECKSUM_MAGIC
    for i in range(nwords):
        s += u32(buf, start + 4 * i)
    return s & 0xFFFFFFFF


def set_file_checksum(f):
    put_u32(f, O_CHECKSUM, checksum(f, 0, O_CHECKSUM // 4))


def empty_file():
    """func_800B8E00: every word before the checksum is 0x99999999."""
    f = bytearray(FILE_SIZE)
    for off in range(0, O_CHECKSUM, 4):
        put_u32(f, off, INIT_MAGIC)
    set_file_checksum(f)
    return f


def save_verify(f):
    """saveVerify (src/ovl1/save_file.c): clamps records, derives the planet
    flags from the world reached, counts the percentage."""
    hop, bumper, checker = struct.unpack_from(">HHH", f, O_HOP)
    put_u16(f, O_HOP, max(hop, 600))
    put_u16(f, O_BUMPER, min(bumper, 200))
    put_u16(f, O_CHECKER, max(checker, 600))
    f[O_SHARDS + 23] = 0          # Ripple Star has no 4th stage
    f[O_SHARDS + 3] = 0           # nor has Pop Star
    f[O_FLAGS + 7] = 0
    count = 2 if u32(f, O_CUTSCENES) & 2 else 0
    world = u32(f, O_WORLD)
    for i in range(5):
        # (u32) i < world - 1, an unsigned compare in the game
        f[O_FLAGS + i] = 1 if i < ((world - 1) & 0xFFFFFFFF) else 0
    if world >= 8:
        f[O_FLAGS + 5] = f[O_FLAGS + 6] = 1
    if world < 6:
        f[O_FLAGS + 5] = f[O_FLAGS + 6] = 0
    for i in range(6):
        if f[O_FLAGS + i]:
            count += PLANET_PERCENT[i]
        for j in range(4):
            b = f[O_SHARDS + 4 * i + j]
            count += (b & 1 != 0) + (b & 2 != 0) + (b & 4 != 0)
    f[O_PERCENT] = count & 0xFF
    f[O_DATA13] = 1 if f[O_FLAGS + 5] else 0
    f[O_DATA14] = 1 if f[O_FLAGS + 6] else 0


def new_file():
    """init_save_file_maybe: a file just started (world 1 stage 1, the opening
    cutscene marked watched, default minigame records)."""
    f = bytearray(FILE_SIZE)
    put_u32(f, O_WORLD, 1)
    put_u32(f, O_LEVEL, 1)
    put_u32(f, O_DATA8, 0)
    put_u32(f, O_CUTSCENES, 1)
    f[O_PERCENT] = 0
    f[O_SOUND] = 1
    f[O_HUD] = 0
    f[O_DATA13] = 0
    for i in range(4):
        f[O_DATA14 + i] = 0
    put_u16(f, O_HOP, 1500)
    put_u16(f, O_BUMPER, 10)
    put_u16(f, O_CHECKER, 2400)
    for i in range(24):
        f[O_SHARDS + i] = 0
    for i in range(8):
        f[O_FLAGS + i] = 0
    for i in range(N_CARD_BYTES):
        f[O_CARDS + i] = 0
    save_verify(f)
    set_file_checksum(f)
    return f


def complete_file():
    """saveForceCompleteFile applied to a freshly started file."""
    f = new_file()
    put_u32(f, O_WORLD, 8)
    put_u32(f, O_LEVEL, 1)
    put_u32(f, O_DATA8, 0)
    f[O_PERCENT] = 0
    put_u32(f, O_CUTSCENES, 0xFFFFFFFF)
    f[O_SOUND] = 1
    for i in range(24):
        f[O_SHARDS + i] = 7
    f[O_SHARDS + 23] = 0
    f[O_SHARDS + 3] = 0
    for i in range(8):
        f[O_FLAGS + i] = 0
    for i in range(7):
        f[O_FLAGS + i] = 1
    for i in range(21):
        f[O_CARDS + i] = 0x55
    save_verify(f)
    set_file_checksum(f)
    return f


def progress_file(world, stage):
    """A started file whose progress marker is at <world>-<stage> (1-based),
    as game_tick leaves it after clearing the stages before it. No shards,
    cards or cutscenes beyond the opening."""
    f = new_file()
    put_u32(f, O_WORLD, world)
    put_u32(f, O_LEVEL, stage)
    save_verify(f)
    set_file_checksum(f)
    return f


def build_image(files, last_file):
    img = bytearray(EEPROM_SIZE)
    used = 0
    for n in range(3):
        f = files[n] if files[n] is not None else empty_file()
        if u32(f, O_LEVEL) != INIT_MAGIC:
            used += 1
        img[FILE_OFFSETS[n]:FILE_OFFSETS[n] + FILE_SIZE] = f
        img[BACKUP_OFFSETS[n]:BACKUP_OFFSETS[n] + FILE_SIZE] = f
    put_u32(img, 0x0, 0)
    put_u32(img, 0x4, last_file)
    put_u32(img, 0x8, used)
    put_u32(img, 0xC, checksum(img, 0, 3))
    return img


def parse_progress(text):
    try:
        n, w, s = (int(x) for x in text.split(":"))
    except ValueError:
        raise argparse.ArgumentTypeError("want FILE:WORLD:STAGE, e.g. 1:4:2")
    if not 1 <= n <= 3 or not 1 <= w <= 7 or not 1 <= s <= STAGES_PER_WORLD[w - 1]:
        raise argparse.ArgumentTypeError(
            "file 1-3, world 1-7, stage within the world (%s)" % "/".join(map(str, STAGES_PER_WORLD)))
    return n, w, s


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split("\n\n", 1)[1])
    ap.add_argument("out", help="output path, e.g. <data-dir>/saves/kirby64.n64.us.1.0.bin")
    ap.add_argument("--complete", type=int, action="append", choices=(1, 2, 3), default=[],
                    metavar="N", help="file N complete (100%%); the default when no file is given is --complete 1")
    ap.add_argument("--new", type=int, action="append", choices=(1, 2, 3), default=[], metavar="N",
                    help="file N freshly started")
    ap.add_argument("--progress", type=parse_progress, action="append", default=[], metavar="N:W:S",
                    help="file N started and progressed to world W, stage S")
    ap.add_argument("--last", type=int, choices=(1, 2, 3), help="file the cursor starts on (default: first used)")
    ap.add_argument("--force", action="store_true", help="overwrite OUT if it exists")
    args = ap.parse_args(argv)

    files = [None, None, None]
    given = 0
    for n in args.new:
        files[n - 1] = new_file(); given += 1
    for n, w, s in args.progress:
        files[n - 1] = progress_file(w, s); given += 1
    for n in args.complete:
        files[n - 1] = complete_file(); given += 1
    if given == 0:
        files[0] = complete_file()
    if args.last is not None:
        last = args.last - 1
    else:
        last = next(i for i in range(3) if files[i] is not None)

    if os.path.exists(args.out) and not args.force:
        print("make_save.py: %s exists (use --force to replace it)" % args.out, file=sys.stderr)
        return 1
    d = os.path.dirname(os.path.abspath(args.out))
    os.makedirs(d, exist_ok=True)
    img = build_image(files, last)
    with open(args.out, "wb") as fh:
        fh.write(img)
    for n in range(3):
        f = files[n]
        if f is None:
            desc = "empty"
        else:
            desc = "world %d stage %d, %d%%, cutscenes 0x%08X" % (u32(f, O_WORLD), u32(f, O_LEVEL),
                                                                 f[O_PERCENT], u32(f, O_CUTSCENES))
        print("file %d: %s" % (n + 1, desc))
    print("wrote %s (%d bytes)" % (args.out, len(img)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
