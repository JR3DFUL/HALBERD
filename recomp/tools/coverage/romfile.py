# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reading the Kirby 64 ROM for the coverage harness (game data lookups)."""
import hashlib
import sys
from pathlib import Path

EXPECTED_SHA1 = "6cea2d46b929a3bb347b060a77fccc83526fb855"


def read_rom(path):
    """The ROM as .z64 (big-endian) bytes, whatever byte order the file has."""
    try:
        data = Path(path).read_bytes()
    except OSError as e:
        sys.exit("coverage: cannot read the ROM %s: %s" % (path, e.strerror))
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
        sys.exit("coverage: %s is not an N64 ROM" % path)
    sha1 = hashlib.sha1(rom).hexdigest()
    if sha1 != EXPECTED_SHA1:
        sys.exit("coverage: %s has sha1 %s; this needs Kirby 64: The Crystal Shards (US), sha1 %s"
                 % (path, sha1, EXPECTED_SHA1))
    return rom
