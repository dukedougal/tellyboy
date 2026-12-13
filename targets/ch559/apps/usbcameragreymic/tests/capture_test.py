#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""g7q_capture's two captures in the CH559 emulator: mic_packet_test.py run on the capture build with the capture
armed from the first packet; the samples captured must be the first samples it put in the ring, in order (the model
agrees with those: mic_packet_test's own check), and the levels captured as many as the frames taken, until full.
    python3 capture_test.py BUILD_DIR"""
import sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
PICTURE, ROW_BYTES, HEADER, SAMPLES = 0x0740, 32, 4, 1518          # mic_sound.h THE BUZZ TESTS
OUT_POINTER, LEVEL_POINTER = PICTURE + ROW_BYTES, PICTURE + ROW_BYTES + 2
OUT_FIRST = PICTURE + ROW_BYTES + HEADER
LEVEL_FIRST = OUT_FIRST + SAMPLES
built = []
original = E.CH559.__init__
def armed(self, *a, **k):
    original(self, *a, **k)
    for at, v in ((OUT_POINTER, OUT_FIRST), (LEVEL_POINTER, LEVEL_FIRST)):
        self.xram[at], self.xram[at + 1] = v & 0xFF, v >> 8
    built.append(self)
E.CH559.__init__ = armed
sys.argv = ['mic_packet_test.py', sys.argv[1]]
g = {'__name__': '__main__', '__file__': os.path.join(HERE, 'mic_packet_test.py')}
try:
    exec(compile(open(os.path.join(HERE, 'mic_packet_test.py')).read(), 'mic_packet_test.py', 'exec'), g)   # its globals kept: the model's ring
except SystemExit as e:
    if e.code: print("mic_packet_test failed on the capture build"); sys.exit(1)
mach = built[0]
out_at = mach.xram[OUT_POINTER] | mach.xram[OUT_POINTER + 1] << 8
level_at = mach.xram[LEVEL_POINTER] | mach.xram[LEVEL_POINTER + 1] << 8
captured = bytes(mach.xram[OUT_FIRST:out_at])
print(f"captured {len(captured)} samples, {level_at - LEVEL_FIRST} levels")
model = bytes(g['ring_model'][:SAMPLES])
same = captured == model
print(f"the samples captured {'are' if same else 'are NOT'} the first {SAMPLES} the model put in the ring")
full = len(captured) == SAMPLES and level_at - LEVEL_FIRST == SAMPLES
print("PASS" if same and full else "FAIL"); sys.exit(0 if same and full else 1)
