#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7a2's bulk-gap instrument (video_run 701$..7019$) in the CH559 emulator: the gap since the last IN in Timer2's
high byte, the longest, and the counts at 1, 2 and 4 ms.     python3 gaps_test.py BUILD_DIR"""
import re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
build = sys.argv[1]
rst = open(build + '/main.rst', errors='replace').read()
start = int(re.search(r'^\s+([0-9A-F]{6})\s+\d+ 701\$:', rst, re.M).group(1), 16)
end = int(re.search(r'^\s+([0-9A-F]{6})\s+\d+ 7019\$:', rst, re.M).group(1), 16)
mach = E.CH559(open(build + '/main.bin', 'rb').read(), {})
T = 0x1380; LAST = T + 119
def issue(th2):
    mach.sfr[0xCD] = th2; mach.pc = start; mach.sfr[E.SFR_SP] = 0xB0
    mach.run_until(lambda m: m.pc == end, 10000)
for i in range(8): mach.xram[LAST + i] = 0
mach.xram[LAST] = 10
fails = 0
for th2, gap in ((12, 2), (40, 28), (45, 5), (120, 75), (140, 20), (5, 121)):   # 121: across the byte's wrap
    issue(th2)
s = bytes(mach.xram[LAST:LAST + 8])
over = [s[2] | s[3] << 8, s[4] | s[5] << 8, s[6] | s[7] << 8]
print("last", s[0], "longest", s[1], "over 1/2/4 ms", over)
if (s[0], s[1], over) != (5, 121, [4, 2, 2]): print("MISMATCH"); fails += 1
print("PASS" if not fails else "FAIL"); sys.exit(fails)
