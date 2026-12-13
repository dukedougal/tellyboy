#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7n's row_begin in assembly against the C it replaces (g7m's row_begin), in the CH559 emulator: every kept line
(even, CROP_TOP up to CROP_END_LINE), random thresholds; picture_at, row_threshold0, pack and column_phase must agree;
and each one's cost.     python3 row_begin_test.py OLD_BUILD_DIR NEW_BUILD_DIR"""
import glob, random, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
CROP_TOP, CROP_END_LINE, CELLS, TILE = 24, 216, 64, 8          # main.c CROP_TOP, CROP_END_LINE, DITHER_CELLS, DITHER_TILE
def load(build):
    sym = {}
    for rst in glob.glob(build + '/*.rst'):
        for line in open(rst, errors='replace'):
            m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
            if m: sym.setdefault(m.group(2), int(m.group(1), 16))
    return E.CH559(open(build + '/main.bin', 'rb').read(), sym), sym
def run(mach, sym, name, line, thresholds):
    for i, v in enumerate(thresholds): mach.xram[sym['_threshold0'] + i] = v
    mach.iram[sym['_frame_line']] = line
    mach.iram[sym['_pack']] = 0x5A; mach.iram[sym['_column_phase']] = 5
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    before = mach.cycles_max
    mach.run_until(lambda m: m.pc == 0xFFF0, 100000)
    out = (mach.iram[sym['_picture_at']] | mach.iram[sym['_picture_at'] + 1] << 8,
           bytes(mach.iram[sym['_row_threshold0']:sym['_row_threshold0'] + TILE]), mach.iram[sym['_pack']], mach.iram[sym['_column_phase']])
    return out, mach.cycles_max - before
old, osym = load(sys.argv[1]); new, nsym = load(sys.argv[2])
if len(sys.argv) > 3 and sys.argv[3] == "qqvga":         # camera-audio-g8: every line of 12..107 a row, against the formula
    QQVGA_TOP, QQVGA_END = 12, 108            # main.c CROP_TOP, CROP_END_LINE in QQVGA YUYV; the picture at LIVE_PICTURE_XRAM 0x0740
    random.seed(4); fails = 0
    for line in range(QQVGA_TOP, QQVGA_END):
        t = [random.randrange(256) for _ in range(CELLS)]
        n, c2 = run(new, nsym, '_row_begin_assembly' if '_row_begin_assembly' in nsym else '_row_begin', line, t)
        row = line - QQVGA_TOP
        want = (0x0740 + row * 32, bytes(t[(row & 7) * 8:(row & 7) * 8 + 8]), 0, 0)
        if n != want: fails += 1; print("line", line, "got", n, "want", want)
    print(f"{QQVGA_END - QQVGA_TOP} kept lines (QQVGA, every line): {fails} differ; {c2} cycles")
    print("PASS" if not fails else "FAIL"); sys.exit(1 if fails else 0)
new_name = '_row_begin_assembly' if '_row_begin_assembly' in nsym else '_row_begin'
random.seed(4); fails = 0; oc = nc = 0
for line in range(CROP_TOP, CROP_END_LINE, 2):
    t = [random.randrange(256) for _ in range(CELLS)]
    o, c1 = run(old, osym, '_row_begin', line, t); n, c2 = run(new, nsym, new_name, line, t)
    oc, nc = max(oc, c1), max(nc, c2)
    if o != n: fails += 1; print("line", line, "old", o, "new", n)
print(f"{(CROP_END_LINE - CROP_TOP) // 2} kept lines: {fails} differ; row_begin {oc} -> {nc} cycles")
print("PASS" if not fails else "FAIL"); sys.exit(1 if fails else 0)
