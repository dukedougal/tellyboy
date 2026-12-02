#!/usr/bin/env python3
# stick_testfile.py -- write the file apps/usbsticktest checks: TELLYBOY.TST on the stick, 32,768 sectors of
# 512 bytes, each "TBSTREAM", its sequence number (4 bytes, little-endian), then byte i of the sector
# = (sequence * 7 + i) mod 256. The layout is apps/usbsticktest/main.c's (MAGIC, SEQUENCE_OFFSET,
# PATTERN_OFFSET, PATTERN_STEP, TEST_FILE_SECTORS) and nowhere else.
#
#   python3 tools/stick_testfile.py [/Volumes/TELLYBOY]
import os, sys

SECTOR_BYTES = 512
SECTORS = 32768
MAGIC = b"TBSTREAM"
PATTERN_OFFSET = 12
PATTERN_STEP = 7

volume = sys.argv[1] if len(sys.argv) > 1 else "/Volumes/TELLYBOY"
path = os.path.join(volume, "TELLYBOY.TST")
with open(path, "wb") as out:
    for sequence in range(SECTORS):
        sector = bytearray((sequence * PATTERN_STEP + i) & 0xFF for i in range(SECTOR_BYTES))
        sector[0:len(MAGIC)] = MAGIC
        sector[8:12] = sequence.to_bytes(4, "little")
        out.write(sector)
    out.flush()
    os.fsync(out.fileno())
print(f"wrote {path}: {SECTORS} sectors ({SECTORS * SECTOR_BYTES // (1 << 20)} MB)")
