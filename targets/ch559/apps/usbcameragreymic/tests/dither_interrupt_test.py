#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""dither_run against the video producer's interrupt at every point (camera-audio-g7k2): the producer interrupt
(the build's own, its SDCC prologue and epilogue and tv_ring_render in it) entered between any two of dither_run's
instructions, as the board does, its picture line rendered through DPTR1; dither_run's output must be unchanged.
g7k's producer did not save DPS and lost the video read: this fails on it.     python3 dither_interrupt_test.py BUILD"""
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
SRC, DST = 0x0800, 0x0900
SENTINEL, ISR_SENTINEL = 0xFFF0, 0xFFE0
def level(y, t, g):
    n = 0
    for k in range(3):
        if y - k * g >= t and y - k * g >= 0 and (k == 0 or y >= k * g): n += 1
        else: break
    return n
def packed(levels):
    out = []
    for i in range(0, len(levels), 4):
        b = 0
        for v in levels[i:i + 4]: b = (b << 2) | v
        out.append(b)
    return bytes(out)
rst_all = "".join(open(f, errors='replace').read() for f in glob.glob(build + '/*.rst'))
producer = rst_all[rst_all.index('_tv_ring_producer_isr:'):]
producer = producer[:producer.index('reti')]
SAVES_DPS = re.search(r'\bC0 A2\b', producer) is not None          # PUSH XBUS_AUX in the producer's own code
LINE_TARGET = 0x0A00
def write(addr, v): mach.write_direct(addr, v)
def producer_interrupt():
    """the producer's interrupt as the board takes it: PC pushed; SDCC's prologue (ACC, B, DPL, DPH of whichever pointer
    is selected, PSW); the DPS save if this build's producer has one (CH559_ISR_SAVE_DPTR); tv_ring_render's picture
    branch, run for real, drawing a line through DPTR1; then all of it undone in reverse"""
    pc = mach.pc
    mach.push(pc & 0xFF); mach.push(pc >> 8)
    for r in (E.SFR_ACC, E.SFR_B, E.SFR_DPL, E.SFR_DPH, E.SFR_PSW): mach.push(mach.sfr[r])
    if SAVES_DPS:
        mach.push(mach.sfr[E.SFR_XBUS_AUX]); write(E.SFR_XBUS_AUX, mach.sfr[E.SFR_XBUS_AUX] & ~E.DPS)
        mach.push(mach.sfr[E.SFR_DPL]); mach.push(mach.sfr[E.SFR_DPH])
    saved_regs = [mach.iram[r] for r in range(8)]            # SDCC's prologue saves the bank's registers too
    mach.iram[sym['_tv_ring_target_low']] = LINE_TARGET & 0xFF; mach.iram[sym['_tv_ring_target_high']] = LINE_TARGET >> 8
    mach.xram[sym['_tv_ring_line']] = 10; mach.xram[sym['_tv_ring_line'] + 1] = 0
    mach.pc = sym['_tv_ring_render']; mach.push(ISR_SENTINEL & 0xFF); mach.push(ISR_SENTINEL >> 8)
    mach.run_until(lambda m: m.pc == ISR_SENTINEL, 200000)
    for r in range(8): mach.iram[r] = saved_regs[r]
    if SAVES_DPS:
        mach.sfr[E.SFR_DPH] = mach.pop(); mach.sfr[E.SFR_DPL] = mach.pop()
        a = mach.pop() & E.DPS; write(E.SFR_XBUS_AUX, mach.sfr[E.SFR_XBUS_AUX] | a)
    for r in (E.SFR_PSW, E.SFR_DPH, E.SFR_DPL, E.SFR_B, E.SFR_ACC): mach.sfr[r] = mach.pop()
    mach.pc = mach.pop() << 8; mach.pc |= mach.pop()
    return 1
def setbit(addr, v):
    byte, bit = 0x20 + (addr >> 3), addr & 7
    mach.iram[byte] = (mach.iram[byte] & ~(1 << bit)) | (v << bit)
setbit(sym['_picture_ready'], 1)                              # the picture branch: the camera's picture is up
STATUS_NONE = 0                                              # main.c STATUS_NONE (prod3; until then the address of a text)
ok = sym.get('_status_sensor_ok', STATUS_NONE)                # no text row: every line the picture's
mach.xram[sym['_status_address']] = ok & 0xFF; mach.xram[sym['_status_address'] + 1] = ok >> 8
random.seed(3)
fails = 0; interrupts = 0; renders = 0

cases = [(c, at) for c in range(3) for at in range(1, 420)]   # every instruction of a 32-pixel run, three runs
for case, at in cases:
    thr = [random.randrange(256) for _ in range(8)]; gap = random.randrange(256)
    px = [random.randrange(256) for _ in range(32)]
    for i, v in enumerate(px): mach.xram[SRC + 2 * i] = v
    for i in range(8): mach.iram[sym['_row_threshold0'] + i] = thr[i]
    mach.iram[sym['_grey_gap']] = gap
    for n, v in (('_pack', 0), ('_column_phase', 0), ('_dither_count', 32)): mach.iram[sym[n]] = v
    for n, v in (('_picture_at', DST), ('_dither_source', SRC)): mach.iram[sym[n]], mach.iram[sym[n] + 1] = v & 0xFF, v >> 8
    for i in range(8): mach.xram[DST + i] = 0
    # the producer: one line due (its slot one behind the consumer's), in the picture
    random.seed(case)
    mach.pc = sym['_dither_run']; mach.sfr[E.SFR_SP] = 0xB0; mach.push(SENTINEL & 0xFF); mach.push(SENTINEL >> 8)
    steps = 0
    while mach.pc != SENTINEL and steps < 100000:
        mach.step(); steps += 1
        if steps == at and mach.pc != SENTINEL:
            renders += producer_interrupt(); interrupts += 1
    out = bytes(mach.xram[DST:DST + 8])
    want = packed([level(y, thr[i % 8], gap) for i, y in enumerate(px)])
    if out != want:
        fails += 1
        if fails < 4: print(f"case {case}: interrupt after {at} instructions: out {out.hex()} want {want.hex()}")
print(f"the producer saves DPS: {SAVES_DPS}")
print(f"{interrupts} interrupts in dither_run, tv_ring_render reached {renders} times; {fails} runs differ")
print("PASS" if not fails else f"FAIL ({fails})"); sys.exit(1 if fails else 0)
