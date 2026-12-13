#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The longest stretch of the main program's work between one bulk IN and the wait for it (video_run, from the held
video packet's handling to 710$): the held packet's handling and, when taken in the same gap, the microphone packet's.
This is the time a SOF can wait for the main program (the speed review's "worst SOF gap"). In the CH559 emulator, no
interrupts: each kind of held video packet is handled from the build's own code (800$), the window run as video_run
runs it with a microphone packet held and not yet due (g7l's deadline not passed), so the build's own choice decides
whether the microphone is taken in that gap; the microphone's own cost is its worst from mic_packet_test.py (given on
the command line) plus timed_mic_packet's wrapper, measured here.
    python3 sof_gap_test.py BUILD_DIR MIC_PACKET_WORST_CYCLES [qqvga]"""
import glob, random, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))   # this directory: the program's sources are one up, the tools three
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))   # tools/ch559_emulate.py, tools/check_build.py
import ch559_emulate as E
build, mic_worst = sys.argv[1], int(sys.argv[2])
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)\s+=\s+0x', line)     # the hand-placed buffers (__at)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
rst = open(build + '/main.rst', errors='replace').read()
window_start = int(re.search(r'^\s+([0-9A-F]{6}) [0-9A-F ]+\[\s*\d+\]\s+\d+\s+jnb\s+_held, 7091\$', rst, re.M).group(1), 16)
window_end = int(re.search(r'^\s+([0-9A-F]{6})\s+\d+ 710\$:', rst, re.M).group(1), 16)
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
def setbit(name, v):
    a = sym[name]; byte, bit = 0x20 + (a >> 3), a & 7
    mach.iram[byte] = (mach.iram[byte] & ~(1 << bit)) | (v << bit)
def getbit(name):
    a = sym[name]; return (mach.iram[0x20 + (a >> 3)] >> (a & 7)) & 1
def w16(name, v, space='iram'):
    mem = mach.iram if space == 'iram' else mach.xram
    mem[sym[name]], mem[sym[name] + 1] = v & 0xFF, v >> 8
PACKET = 64
WHITE = 255
LEVELS_SUM, LEVELS_SEARCH = 1, 2                     # main.c's levels stages
MIC_DEADLINE_UNITS = 8                                # MIC_DEADLINE_UNITS_FOR_ASSEMBLY (g7l)
LANDED_AT = 42                                        # MIC_LANDED_AT_FOR_ASSEMBLY (g7l)
random.seed(9)
bins = [0] * 64
for _ in range(1536): bins[min(63, max(0, int(random.gauss(30, 8))))] += 1
def run(frame_line, line_byte, stage, label, overdue=False):
    setbit('_held', 1); setbit('_mic_held', 1); setbit('_have_frame', 1); setbit('_payload_bad', 0); setbit('_frame_bad', 0)
    setbit('_landing_b', 0)
    mach.xram[sym['_held_length']] = PACKET
    w16('_payload_position', PACKET)
    mach.iram[sym['_frame_line']] = frame_line; w16('_line_byte', line_byte)
    slot = sym['_usb_slot_b']
    for i in range(PACKET): mach.xram[slot + i] = WHITE
    for i in range(8): mach.iram[sym['_row_threshold0'] + i] = 0
    for i in range(64): mach.xram[sym['_threshold0'] + i] = 0
    mach.iram[sym['_grey_gap']] = 0; mach.iram[sym['_column_phase']] = 0; mach.iram[sym['_pack']] = 0
    w16('_picture_at', sym['_picture'])
    h = sym['_level_histogram']
    for i, v in enumerate(bins): mach.xram[h + 2 * i] = v & 0xFF; mach.xram[h + 2 * i + 1] = v >> 8
    if stage == LEVELS_SEARCH:                        # the sum first (stage 1, a line earlier), as the field runs it
        mach.xram[sym['_report'] + 40] = LEVELS_SUM
        mach.pc = sym['_levels_step']; mach.sfr[E.SFR_SP] = 0x90; mach.push(0xF0); mach.push(0xFF)
        mach.run_until(lambda m: m.pc == 0xFFF0, 1_000_000)
    mach.xram[sym['_report'] + 40] = stage
    mach.xram[sym['_report'] + LANDED_AT] = 100                                 # TH2 when the microphone landed
    mach.sfr[0xCD] = 100 + (MIC_DEADLINE_UNITS if overdue else 0)               # TH2 now: just landed, or due
    mach.pc = window_start; mach.sfr[E.SFR_SP] = 0x90
    start = mach.cycles_max; split = None; steps = 0
    while mach.pc != window_end:
        if mach.pc == sym['_timed_mic_packet'] and split is None: split = mach.cycles_max
        if mach.pc == sym['_mic_packet']:                  # its own cost is mic_packet_test's worst: skip it here
            mach.pc = mach.pop() << 8; mach.pc |= mach.pop()
            continue
        mach.step(); steps += 1
        if steps > 200000: raise SystemExit(f"{label}: no end, pc {mach.pc:04X}")
    video = (split if split is not None else mach.cycles_max) - start
    return label, video, split is not None, mach.cycles_max - start - video

QQVGA = len(sys.argv) > 3 and sys.argv[3] == "qqvga"     # camera-audio-g8: every line kept, the crop from line 12
if QQVGA:
    scenarios = [(5, 100, 0, "cheap: a line above the crop"), (30, 96, 0, "drawing: 32 white pixels mid-crop"),
                 (30, 32, 0, "drawing: the row's start (row_begin) and 32 white pixels"),
                 (7, 280, 2, "a line end with the levels' longest stage (2, the search)"),
                 (7, 280, 2, "the same, the microphone 512 us overdue (a stalled stream)", True)]
else:
    scenarios = [(31, 100, 0, "cheap: an odd line, mid-crop"), (30, 96, 0, "drawing: 32 white pixels mid-crop"),
                 (30, 32, 0, "drawing: the row's start (row_begin) and 32 white pixels"),
                 (23, 280, 2, "a line end with the levels' longest stage (2, the search)"),
                 (23, 280, 2, "the same, the microphone 512 us overdue (a stalled stream)", True)]
results = [run(*sc) for sc in scenarios]
print(f"{build}: a held microphone packet costs up to {mic_worst} cycles (mic_packet_test) plus timed_mic_packet's wrapper")
worst = 0; gaps = []
for label, video, taken, mic_here in results:
    gap = video + (mic_worst + mic_here if taken else 0)
    worst = max(worst, gap); gaps.append((gap, 'overdue' in label))
    print(f"  {label:60s} video {video:5d}, microphone {'taken (wrapper ' + str(mic_here) + ')' if taken else 'left'} -> gap {gap:5d} cycles")
print(f"worst gap in the steady stream: {max(g for g, o in gaps if not o)} cycles; with a stalled stream: {worst} ({worst / 48:.0f} us at 48 MHz), before interrupts")
