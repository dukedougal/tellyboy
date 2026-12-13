#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dither_run's cost a packet (32 kept pixels: 64 bytes of a kept line, every other byte) against the scene, in the
CH559 emulator; and its output, for comparing an equivalent version.     python3 dither_cost.py BUILD_DIR"""
import glob, random, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
build = sys.argv[1]
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
SRC, DST, PIXELS = 0x0800, 0x0900, 32
def run(pixels, thresholds, gap, phase=0):
    for i, v in enumerate(pixels): mach.xram[SRC + 2 * i] = v
    for i in range(8): mach.iram[sym['_row_threshold0'] + i] = thresholds[i]
    mach.iram[sym['_grey_gap']] = gap
    for n, v in (('_pack', 0), ('_pack_bits', 0), ('_column_phase', phase), ('_dither_count', len(pixels))):
        if n in sym: mach.iram[sym[n]] = v
    for n, v in (('_picture_at', DST), ('_dither_source', SRC)): mach.iram[sym[n]], mach.iram[sym[n] + 1] = v & 0xFF, v >> 8
    for i in range(len(pixels) // 4): mach.xram[DST + i] = 0
    mach.pc = sym['_dither_run']; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    before = mach.cycles_max
    mach.run_until(lambda m: m.pc == 0xFFF0, 100000)
    return mach.cycles_max - before, bytes(mach.xram[DST:DST + len(pixels) // 4])
random.seed(1)
thr = [60, 68, 64, 72, 62, 70, 66, 74]; gap = 40
scenes = {
    'black (0)': [0] * PIXELS, 'white (255)': [255] * PIXELS, 'mid-grey (100)': [100] * PIXELS,
    'just under the top threshold (139)': [139] * PIXELS, 'noise': [random.randrange(256) for _ in range(PIXELS)],
    'edges (0/255)': [0, 255] * (PIXELS // 2)}
for name, px in scenes.items():
    c, out = run(px, thr, gap)
    print(f"{name:36s} {c:5d} cycles a packet ({c / PIXELS:.1f} a pixel)  out {out.hex()}")
# the per-kept-line and per-frame C the held packet's handling also runs
def call(name):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    before = mach.cycles_max
    mach.run_until(lambda m: m.pc == 0xFFF0, 3_000_000)
    return mach.cycles_max - before
mach.iram[sym['_frame_line']] = 40
print("row_begin", call('_row_begin'), "cycles; site_account inside it")
print("frame_begin", call('_frame_begin'), "cycles (levels_update on an empty histogram)")
