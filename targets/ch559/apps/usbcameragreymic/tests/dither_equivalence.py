#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7f's balanced dither_run against the old one's arithmetic (the level is how many of t, t + gap, t + 2 gap the
pixel reaches, each compare made on Y less whole gaps with no wrap), over every Y, random thresholds and gaps
(including 0 and gaps whose multiples pass 255), every column phase.     python3 dither_equivalence.py BUILD_DIR"""
import random, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
exec(open(os.path.join(HERE, 'dither_cost.py')).read().split("random.seed(1)")[0])
def level(y, t, g):
    n = 0
    if y < t: return 0
    n = 1
    if y < g: return n
    y -= g
    if y < t: return n
    n = 2
    if y < g: return n
    y -= g
    return 3 if y >= t else 2
def packed(levels):
    out = []
    for i in range(0, len(levels), 4):
        b = 0
        for v in levels[i:i + 4]: b = (b << 2) | v
        out.append(b)
    return bytes(out)
random.seed(7)
bad = runs = 0
cases = [([0] * 8, 0), ([255] * 8, 255), ([200] * 8, 100)] + [([random.randrange(256) for _ in range(8)], random.choice([0, 1, 30, 85, 128, 200, random.randrange(256)])) for _ in range(150)]
for thr, gap in cases:
    ys = list(range(256)); random.shuffle(ys)
    for k in range(0, 256, 32):
        px = ys[k:k + 32]
        _, out = run(px, thr, gap)
        want = packed([level(y, thr[i % 8], gap) for i, y in enumerate(px)])
        runs += 1
        if out != want:
            bad += 1
            if bad < 4: print("MISMATCH", thr, gap, px[:8], out.hex(), want.hex())
print(f"{runs} runs of 32 pixels ({runs * 32} pixels): {bad} differ from the old arithmetic")
# runs split at random points, the state carried from one to the next as video_run does (pack, the column phase,
# picture_at, the source): a packet's kept pixels end anywhere in a tile row (camera-audio-g7k's fixed bit positions)
def run_split(px, thr, gap, cuts):
    for i, v in enumerate(px): mach.xram[SRC + 2 * i] = v
    for i in range(8): mach.iram[sym['_row_threshold0'] + i] = thr[i]
    mach.iram[sym['_grey_gap']] = gap
    for n, v in (('_pack', 0), ('_pack_bits', 0), ('_column_phase', 0)):
        if n in sym: mach.iram[sym[n]] = v
    for n, v in (('_picture_at', DST),): mach.iram[sym[n]], mach.iram[sym[n] + 1] = v & 0xFF, v >> 8
    for i in range(len(px) // 4): mach.xram[DST + i] = 0
    start = 0
    for end in cuts + [len(px)]:
        src = SRC + 2 * start
        mach.iram[sym['_dither_source']], mach.iram[sym['_dither_source'] + 1] = src & 0xFF, src >> 8
        mach.iram[sym['_dither_count']] = end - start
        mach.pc = sym['_dither_run']; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
        mach.run_until(lambda m: m.pc == 0xFFF0, 100000)
        start = end
    return bytes(mach.xram[DST:DST + len(px) // 4])
split_bad = 0
for t in range(300):
    thr = [random.randrange(256) for _ in range(8)]; gap = random.randrange(256)
    px = [random.randrange(256) for _ in range(32)]
    cuts = sorted(random.sample(range(1, 32), random.randint(1, 6)))
    if run_split(px, thr, gap, cuts) != packed([level(y, thr[i % 8], gap) for i, y in enumerate(px)]):
        split_bad += 1
print(f"300 packets split into 2-7 runs: {split_bad} differ")
sys.exit(1 if bad or split_bad else 0)
