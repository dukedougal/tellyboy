#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE DARK-FRAME TRACE (camera-audio-g8t) against the production build, in the CH559 emulator:
 1. dither_run draws the same picture bytes as the production build's, whole runs and split runs, and adds to the
    trace's count (slice bytes 0-1, carry included) exactly the pixels it drew above level 0;
 2. row_begin draws kept row k into picture row k / 2 (rows 0-47 shown) with the thresholds of row k's tile row;
 3. frame_begin's snapshot and trace_field's record: the bytes laid out as main.c THE DARK-FRAME TRACE says, the level-0
    count from pixels_converted less the count above zero, the sensor's value and register index when one is fresh.
    python3 trace_test.py PRODUCTION_BUILD TRACE_BUILD"""
import glob, random, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
def load(build):
    sym = {}
    for rst in glob.glob(build + '/*.rst'):
        for line in open(rst, errors='replace'):
            m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
            if m: sym.setdefault(m.group(2), int(m.group(1), 16))
    # a buffer placed with __at (the slice, main.c SLICE_XRAM) has no label in a listing: the map has it
    for name, address in E.parse_map(build + '/main.map').items(): sym.setdefault(name, address)
    return E.CH559(open(build + '/main.bin', 'rb').read(), sym), sym
prod, psym = load(sys.argv[1]); trace, tsym = load(sys.argv[2])
SRC, DST = 0x0800, 0x0900
PICTURE, ROW_BYTES, TRACE_XRAM, RECORD = 0x0740, 32, 0x0740 + 48 * 32, 6   # main.c LIVE_PICTURE_XRAM, TRACE_XRAM
def call(mach, sym, name, limit=200000):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    mach.run_until(lambda m: m.pc == 0xFFF0, limit)
def put16i(mach, sym, name, v): mach.iram[sym[name]], mach.iram[sym[name] + 1] = v & 0xFF, v >> 8
def put16x(mach, address, v): mach.xram[address], mach.xram[address + 1] = v & 0xFF, (v >> 8) & 0xFF
def get16x(mach, address): return mach.xram[address] | mach.xram[address + 1] << 8
def level(y, t, g):
    n = 0
    for k in range(3):
        if y >= t + k * g: n += 1
        else: break
    return n
def dither(mach, sym, px, thr, gap, cuts):
    for i, v in enumerate(px): mach.xram[SRC + 2 * i] = v
    for i in range(8): mach.iram[sym['_row_threshold0'] + i] = thr[i]
    mach.iram[sym['_grey_gap']] = gap; mach.iram[sym['_pack']] = 0; mach.iram[sym['_column_phase']] = 0
    put16i(mach, sym, '_picture_at', DST)
    for i in range(len(px) // 4): mach.xram[DST + i] = 0
    start = 0
    for end in cuts + [len(px)]:
        put16i(mach, sym, '_dither_source', SRC + 2 * start); mach.iram[sym['_dither_count']] = end - start
        call(mach, sym, '_dither_run'); start = end
    return bytes(mach.xram[DST:DST + len(px) // 4])
random.seed(11); fails = 0
for case in range(400):
    thr = [random.randrange(256) for _ in range(8)]; gap = random.choice([0, 1, 20, 40, 85, random.randrange(256)])
    px = [random.randrange(256) for _ in range(32)]
    cuts = sorted(random.sample(range(1, 32), random.randint(0, 5)))
    count_before = random.choice([0, 0x00F0, 0x01FE, 0xFFF0 & 0x7FFF])
    put16x(trace, tsym['_slice'], count_before)
    a = dither(prod, psym, px, thr, gap, cuts); b = dither(trace, tsym, px, thr, gap, cuts)
    above = sum(1 for i, y in enumerate(px) if level(y, thr[i % 8], gap) > 0)
    got = get16x(trace, tsym['_slice']) - count_before
    if a != b or got != above:
        fails += 1
        if fails < 5: print("dither differs:", a.hex(), b.hex(), "above zero", got, "want", above)
print(f"1. dither_run, 400 packets (0-5 cuts): {fails} differ from production or miscount")
f1 = fails
# 2. row_begin
fails = 0; CROP_TOP, CROP_END = 12, 108
for line in range(CROP_TOP, CROP_END):
    t = [random.randrange(256) for _ in range(64)]
    for i, v in enumerate(t): trace.xram[tsym['_threshold0'] + i] = v
    trace.iram[tsym['_frame_line']] = line
    call(trace, tsym, '_row_begin_assembly')
    k = line - CROP_TOP
    got = (trace.iram[tsym['_picture_at']] | trace.iram[tsym['_picture_at'] + 1] << 8,
           bytes(trace.iram[tsym['_row_threshold0']:tsym['_row_threshold0'] + 8]))
    want = (PICTURE + (k >> 1) * ROW_BYTES, bytes(t[(k & 7) * 8:(k & 7) * 8 + 8]))
    if got != want: fails += 1; print("row", k, got, want)
print(f"2. row_begin, {CROP_END - CROP_TOP} kept lines: {fails} differ")
f2 = fails
# 3. the snapshot and the record
fails = 0
FRAME_BYTES = 160 * 120 * 2
S = tsym['_slice']
def field(held_unsafe=True):
    trace.write_bit(tsym['_held'], 1 if held_unsafe else 0); trace.write_bit(tsym['_landing_b'], 1)
    call(trace, tsym, '_trace_field', 2_000_000)
call(trace, tsym, '_trace_start')
records = []
for n in range(5):
    low, high, low_s, high_fixed = random.randrange(0, 64) << 2, random.randrange(0, 64) << 2, random.randrange(256), random.randrange(65536)
    trace.xram[tsym['_histogram_low_level']] = low; trace.xram[tsym['_histogram_high_level']] = high
    trace.xram[tsym['_thresholds_low']] = low_s; put16x(trace, tsym['_level_high_fixed'], high_fixed)
    put16x(trace, tsym['_histogram_total'], 1500 + n)
    kept_at = get16x(trace, S + 2)
    kept = random.choice([12288, 9000, 300]); above = random.randrange(kept + 1)
    pc = tsym['_pixels_converted']
    total = (kept_at + kept) & 0xFFFF
    for i in range(4): trace.xram[pc + i] = (total >> (8 * i)) & 0xFF if i < 2 else 0
    put16x(trace, S, above)
    whole = n != 2
    trace.write_bit(tsym['_have_frame'], 1); trace.write_bit(tsym['_frame_bad'], 0 if whole else 1)
    fb = tsym['_frame_bytes']
    for i in range(4): trace.xram[fb + i] = (FRAME_BYTES >> (8 * i)) & 0xFF
    call(trace, tsym, '_frame_begin')
    fresh = n == 3
    want = bytearray([(low >> 2) | (0x40 if whole else 0), high >> 2, low_s, high_fixed >> 8, min(255, (kept - above) >> 6), 0])
    if fresh:
        # sensor_value, sensor_fresh, sensor_fresh_register in trace_state_t: after records(2) pending(1) snapshot(6)
        # totals(4) lost(2) step register polls(3): offsets 4+2... read them from the struct layout below
        base = S + 2 + 2 + 2 + 1 + 6 + 4 + 2 + 3
        trace.xram[base] = 0x5A; trace.xram[base + 1] = 1; trace.xram[base + 2] = 2
        want[0] |= 0x80; want[1] |= 2 << 6; want[5] = 0x5A
    field()
    got = bytes(trace.xram[TRACE_XRAM + n * RECORD:TRACE_XRAM + (n + 1) * RECORD])
    if got != bytes(want): fails += 1; print("record", n, got.hex(), "want", bytes(want).hex())
records_written = get16x(trace, S + 4)
least, most = get16x(trace, S + 2 + 2 + 2 + 1 + 6), get16x(trace, S + 2 + 2 + 2 + 1 + 6 + 2)
if records_written != 5 or (least, most) != (1500, 1504): fails += 1; print("records", records_written, "totals", least, most)
print(f"3. five frames snapshotted and recorded: {fails} differ")
f3 = fails
print("PASS" if not (f1 or f2 or f3) else "FAIL"); sys.exit(1 if f1 or f2 or f3 else 0)
