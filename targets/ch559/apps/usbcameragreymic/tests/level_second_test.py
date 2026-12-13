#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7c's mic_level_second (g8x: the expander's threshold, 2.0 x the floor's mean, in byte 3, and the gain's cap from the expanded floor) in the CH559 emulator: a finished window into the quiet and loud means, the floor (down at
once, up a sixteenth), and the gate's thresholds from it.     python3 level_second_test.py BUILD_DIR [--production]
--production: the production build keeps no loud mean (a statistic); every other value is checked as before."""
import glob, random, re, struct, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
PRODUCTION = '--production' in sys.argv
if PRODUCTION: sys.argv.remove('--production')
build = sys.argv[1]
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
L = sym['_report']
def call(name):
    mach.pc = sym[name]; mach.sfr[E.SFR_SP] = 0xB0; mach.push(0xF0); mach.push(0xFF)
    mach.run_until(lambda m: m.pc == 0xFFF0, 2_000_000)
for i in range(40): mach.xram[L + i] = 0
mach.xram[L + 19], mach.xram[L + 20] = 0xFF, 0xFF                     # quiet starts at its most
fails = 0
expected_loud = [96, 160, 160] + [0] * 64              # the loud means the report build keeps, in the order of the windows
def window(total, frames):
    mach.xram[L + 5] = 1
    mach.xram[L + 11:L + 15] = struct.pack('<I', total); mach.xram[L + 15:L + 17] = struct.pack('<H', frames)
    call('_mic_level_second')
    quiet, loud, floor = struct.unpack_from('<HHH', bytes(mach.xram[L + 19:L + 25]))
    if PRODUCTION: loud = expected_loud.pop(0)       # not kept: the test's own figure stands in, so the rest compares
    return quiet, loud, floor, mach.xram[L + 3], mach.xram[L + 4], mach.xram[L + 5], mach.xram[L + 27]
r = window(6 * 7800, 7800)             # mean 6.0 LSB: x16 = 96
print(r); fails += r != (96, 96, 96, 12, 0, 0, 188)       # threshold 96 x 32 >> 8 = 12, cap 18,062 / 96 = 188
r = window(10 * 7800, 7800)            # louder but under twice it: noise-like, the floor rises a 128th, at least 1 (g7j)
print(r); fails += r != (96, 160, 97, 12, 0, 0, 186)
r = window(2 * 7800, 7800)             # quieter: the floor follows at once
print(r); fails += r != (32, 160, 32, 4, 0, 0, 255)       # the cap held to the gain's top
# 30 s of continuous speech after 3 s of a 3.5 LSB room (g7c's run): the floor must stay near the room's
for i in range(40): mach.xram[L + i] = 0
mach.xram[L + 19], mach.xram[L + 20] = 0xFF, 0xFF
for _ in range(3): r = window(int(3.5 * 7800), 7800)
random.seed(4)
floors = []
for second in range(30):
    r = window(int(random.uniform(20, 45) * 7800), 7800)
    floors.append(r[2] / 16)
print(f"speech: the floor over 30 s {min(floors):.2f}..{max(floors):.2f} LSB (the room 3.5); thresholds at the end close {r[3]} open {r[4]}")
fails += max(floors) > 2 * 3.5 + 0.01
print("PASS" if not fails else f"FAIL ({fails})"); sys.exit(1 if fails else 0)
