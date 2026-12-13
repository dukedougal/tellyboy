#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7b's held-packet handler instrument (video_run 868$): the handling's time in Timer2 high-byte units since ticks_at,
its longest, and the count over HANDLER_OVER_UNITS (2: counted at 3 or more).     python3 handler_test.py BUILD_DIR"""
import glob, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
build = sys.argv[1]
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
rst = open(build + '/main.rst', errors='replace').read()
start = int(re.search(r'^\s+([0-9A-F]{6})\s+\d+ 868\$:', rst, re.M).group(1), 16)
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
T = 0x1380; LONGEST = T + 116
for i in range(3): mach.xram[LONGEST + i] = 0
for i in range(4): mach.xram[sym['_conversion_ticks'] + i] = 0
fails = 0
for at, now in ((10, 11), (20, 23), (250, 4), (40, 42), (100, 107)):      # 1, 3, 10 (across the wrap), 2, 7 units
    mach.xram[sym['_ticks_at']] = at; mach.sfr[0xCD] = now
    mach.pc = start; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    mach.run_until(lambda m: m.pc == 0xFFF0, 10000)
longest, over = mach.xram[LONGEST], mach.xram[LONGEST + 1] | mach.xram[LONGEST + 2] << 8
ticks = sum(mach.xram[sym['_conversion_ticks'] + i] << (8 * i) for i in range(4))
print("longest", longest, "over", over, "conversion ticks", ticks)
if (longest, over, ticks) != (10, 3, 23): print("MISMATCH"); fails += 1
print("PASS" if not fails else "FAIL"); sys.exit(fails)
