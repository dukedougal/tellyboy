#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7l's choice of when to take the held microphone packet (video_run 7091$..710$), in the CH559 emulator: taken
after a held video packet that drew nothing; after one that drew, only once 8 high-byte units of Timer2 (512 us) have
passed since it landed (across the byte's wrap too); never with none held.     python3 cheap_gap_test.py BUILD_DIR"""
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
at = lambda label: int(re.search(r'^\s+([0-9A-F]{6})\s+\d+ ' + re.escape(label) + r':', rst, re.M).group(1), 16)
start, stop = at('7091$'), at('710$')
take = sym['_timed_mic_packet']
bits = {n: sym[n] for n in ('_mic_held', '_held_costly')}      # bit addresses (the listing's, as the JB encodes them)
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
def setbit(addr, v):
    byte, bit = 0x20 + (addr >> 3), addr & 7
    mach.iram[byte] = (mach.iram[byte] & ~(1 << bit)) | (v << bit)
def getbit(addr): return (mach.iram[0x20 + (addr >> 3)] >> (addr & 7)) & 1
fails = 0
for held, drew, landed, now, want in ((1, 0, 10, 11, True), (1, 1, 10, 17, False), (1, 1, 10, 18, True), (1, 1, 250, 1, False),
                                      (1, 1, 250, 2, True), (0, 0, 10, 11, False)):
    setbit(bits['_mic_held'], held); setbit(bits['_held_costly'], drew)
    mach.xram[sym['_report'] + 42] = landed; mach.sfr[0xCD] = now
    mach.pc = start; mach.sfr[E.SFR_SP] = 0xB0
    mach.run_until(lambda m: m.pc in (stop, take), 1000)
    taken = mach.pc == take
    print(f"held {held} drew {drew} landed {landed} now {now}: {'taken' if taken else 'left'}")
    if taken != want: fails += 1; print("  MISMATCH")
print("PASS" if not fails else "FAIL"); sys.exit(fails)
