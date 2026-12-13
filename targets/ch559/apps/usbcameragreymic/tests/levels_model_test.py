#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The levels a stage a line (levels_step) against a model of main.c's arithmetic, in the CH559 emulator, frame after
frame: the histogram's total, the low target (1.95 %) and high limit (4.7 % clipped) searched bin by bin, the smoothing
(0.148 of the distance a frame, unsigned both ways: camera-audio-g8f), the span held to LEVEL_MIN_SPAN, the gap, and the
64 thresholds. Scenes include jumps of 128 levels and more, which g8's int16 difference wrapped (this fails on g8).
    python3 levels_model_test.py BUILD_DIR"""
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
RANKS = [58, 4, 53, 44, 39, 56, 3, 43, 48, 14, 37, 1, 20, 34, 27, 9, 19, 31, 61, 25, 50, 13, 62, 38, 52, 6, 45, 10, 57, 5, 42, 24,
         29, 59, 21, 41, 32, 18, 54, 0, 47, 15, 36, 2, 26, 46, 35, 12, 40, 8, 55, 49, 63, 7, 22, 60, 33, 23, 28, 17, 11, 30, 51, 16]
STAGE_AT, LEVELS_SUM, STAGES, BINS, MIN_SPAN = 40, 1, 8, 64, 32
def call(name):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    mach.run_until(lambda m: m.pc == 0xFFF0, 3_000_000)
def u16(name): return mach.xram[sym[name]] | mach.xram[sym[name] + 1] << 8
class Model:
    started = False; low = high = 0
    def frame(self, bins):
        total = sum(bins)
        if total:
            low_target = (total >> 6) + (total >> 8)
            high_limit = total - ((total >> 5) + (total >> 6))
            count, lo, hi = 0, 0, 255
            for b, v in enumerate(bins):
                count += v
                if count <= low_target: lo = b << 2
                if count <= high_limit: hi = b << 2
            if not self.started: self.low, self.high, self.started = lo << 8, hi << 8, True
            else:
                step = lambda d: (d >> 3) + (d >> 6) + (d >> 7)
                for name, target in (('low', lo << 8), ('high', hi << 8)):
                    level = getattr(self, name)
                    setattr(self, name, level + step(target - level) if target >= level else level - step(level - target))
        low, high = self.low >> 8, self.high >> 8
        span = max(high - low if high > low else 0, MIN_SPAN)
        gap = (span * 171) >> 9
        thresholds = bytes(min(255, low + ((span * (((2 * r + 1) * 171) >> 8)) >> 8)) for r in RANKS)
        return thresholds, gap, self.low, self.high
model = Model()
mach.xram[sym['_levels_started']] = 0
random.seed(8); fails = 0
for frame in range(80):
    kind = frame % 5
    mean = random.choice([8, 20, 60, 150, 230]) if kind else random.randrange(0, 256)
    sd = random.randrange(1, 30)
    samples = 0 if frame == 13 else random.choice([1536, 1536, 700, 40])
    bins = [0] * BINS
    for _ in range(samples): bins[min(63, max(0, int(random.gauss(mean, sd)) >> 2))] += 1
    h = sym['_level_histogram']
    for i, v in enumerate(bins): mach.xram[h + 2 * i] = v & 0xFF; mach.xram[h + 2 * i + 1] = v >> 8
    mach.xram[sym['_report'] + STAGE_AT] = LEVELS_SUM
    for _ in range(STAGES): call('_levels_step')
    got = (bytes(mach.xram[sym['_threshold0']:sym['_threshold0'] + 64]), mach.iram[sym['_grey_gap']], u16('_level_low_fixed'), u16('_level_high_fixed'))
    want = model.frame(bins)
    if got != want:
        fails += 1
        if fails < 4: print("frame", frame, "got", got[1:], "want", want[1:])
print(f"80 frames, means 0-255 and jumps of up to 222 levels: {fails} differ from the model")
print("PASS" if not fails else "FAIL"); sys.exit(1 if fails else 0)
