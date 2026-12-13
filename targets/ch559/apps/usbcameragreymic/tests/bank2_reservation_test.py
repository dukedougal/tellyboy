#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE LEVEL'S FAST STATE KEEPS REGISTER BANK 2 TO ITSELF (2026-12-06), read from the build's link map.
mic_sound.c places level_fast at 0x10-0x17 with __at, which does not reserve the bytes: only an area named REG_BANK_2
does. The production build lost the area with the telemetry's __using(2) interrupt, the linker put tv_ring's producer
variables at 0x10-0x15, every microphone packet rewrote them, and the board crashed at once (eda702c3). Checked:
  - the map has a REG_BANK_2 area of 8 bytes at 0x10;
  - no symbol but _level_fast lies in 0x10-0x17.
Fails on eda702c3's build; passes once mic_sound.c reserves the bank itself.
    python3 bank2_reservation_test.py BUILD_DIR"""
import re, sys
BANK_2_FIRST, BANK_2_BYTES = 0x10, 8                 # PSW RS1:RS0 = 10: R0-R7 at 0x10-0x17 (8051 direct RAM)
OWNER = '_level_fast'                                 # mic_sound.c THE LEVEL'S FAST STATE
build = sys.argv[1]
text = open(build + '/main.map', errors='replace').read()
fails = []
area = re.search(r'^REG_BANK_2\s+([0-9A-F]{8})\s+([0-9A-F]{8})', text, re.M)
if not area:
    fails.append("no REG_BANK_2 area: bank 2 is not reserved")
elif (int(area.group(1), 16), int(area.group(2), 16)) != (BANK_2_FIRST, BANK_2_BYTES):
    fails.append(f"REG_BANK_2 at {area.group(1)} size {area.group(2)}, not 0x10 size 8")
intruders = sorted({(int(a, 16), name) for a, name in re.findall(r'^\s+([0-9A-F]{8})\s+(_\w+)\s+\w+\s*$', text, re.M)
                    if BANK_2_FIRST <= int(a, 16) < BANK_2_FIRST + BANK_2_BYTES and name != OWNER})
for address, name in intruders:
    fails.append(f"{name} placed at {address:#04x}, inside bank 2")
for f in fails: print("FAIL:", f)
print(f"{build}: bank 2 {'reserved, ' + OWNER + ' alone in it' if not fails else 'NOT kept to ' + OWNER}")
print("PASS" if not fails else f"FAIL ({len(fails)})")
sys.exit(1 if fails else 0)
