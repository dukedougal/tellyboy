#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE SMOOTHING'S WRAP (camera-audio-g8t, Task 1): levels_settle's step, (target << 8) - level, cast to int16, wraps
when the target is 128 or more levels from the smoothed level, so the level moves the wrong way and can pass 0 or 255.
Runs the build's own levels_step in the CH559 emulator: the smoothed low held at a dark scene's, then one frame whose
histogram is all bright; prints the smoothed levels frame by frame. With the fix, every level must move towards its
target and stay within it.     python3 smoothing_wrap_test.py BUILD_DIR [--expect-fixed]"""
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
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
STAGE_AT, LEVELS_SUM, STAGES, BINS, SAMPLES = 40, 1, 8, 64, 1536
def call(name):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    mach.run_until(lambda m: m.pc == 0xFFF0, 3_000_000)
def u16(name): return mach.xram[sym[name]] | mach.xram[sym[name] + 1] << 8
def put16(name, v): mach.xram[sym[name]] = v & 0xFF; mach.xram[sym[name] + 1] = v >> 8
def frame(bin_of_all):
    h = sym['_level_histogram']
    for i in range(BINS):
        v = SAMPLES if i == bin_of_all else 0
        mach.xram[h + 2 * i] = v & 0xFF; mach.xram[h + 2 * i + 1] = v >> 8
    mach.xram[sym['_report'] + STAGE_AT] = LEVELS_SUM
    for _ in range(STAGES): call('_levels_step')
    return u16('_level_low_fixed') / 256, u16('_level_high_fixed') / 256
fails = 0
for start_low, start_high, target_bin, label in ((10, 60, 38, "a dark scene, then a frame all at Y 152 (low's target +142)"),
                                                 (20, 250, 25, "a bright scene, then a frame all at Y 100 (high's target -150)")):
    mach.xram[sym['_levels_started']] = 1
    put16('_level_low_fixed', start_low << 8); put16('_level_high_fixed', start_high << 8)
    target = target_bin << 2
    print(label)
    low, high = start_low, start_high
    for n in range(8):
        new_low, new_high = frame(target_bin)
        toward = lambda old, new: min(old, target) - 0.01 <= new <= max(old, target) + 0.01
        ok = toward(low, new_low) and toward(high, new_high)
        print(f"  frame {n}: low {new_low:7.2f} high {new_high:7.2f} (target {target}){'' if ok else '   <- moved away from its target'}")
        if not ok: fails += 1
        low, high = new_low, new_high
expect_fixed = '--expect-fixed' in sys.argv
if expect_fixed:
    print("PASS" if not fails else f"FAIL: {fails} frames moved a level away from its target"); sys.exit(1 if fails else 0)
print(f"{fails} frames moved a level away from its target (the defect, when nonzero)")
