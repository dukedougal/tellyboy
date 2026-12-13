#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE PICTURE SURVIVES THE START (2026-12-06): the build's main.bin from reset in the CH559 emulator, with the video's
reload (INT0) and producer (Timer0) interrupts running, to the wait for the camera; then the build's own mic_start,
run as main runs it, with only its USB and audio-driver calls answered at once (camera_bridge_read and _write return
USB_STICK_OK, audio_sd_init, _enable and _stream return; the emulator has no USB engine and no UART1); then
RUN_AFTER_CYCLES more of the video. Checked:
  - after mic_start, the fields keep coming (at least FIELDS_LEAST in RUN_AFTER_CYCLES) and no line is late;
  - every interrupt enabled in IE and IE_EX when mic_start returns has a handler at its vector, not a bare RETI.
The production build eda702c3 fails it: mic_start's writes to register bank 2, unreserved there, landed on tv_ring's
producer variables, and the video stopped (no field more, 21,854 late lines in 170 ms).
    python3 start_survival_test.py BUILD_DIR"""
import glob, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))
import ch559_emulate as E

build = sys.argv[1]
sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
SENTINEL = 0xFFF0
BOOT_LIMIT_CYCLES = 40_000_000                 # reset to the camera wait took about 8 M cycles (2026-12-06)
RUN_AFTER_CYCLES = 8_000_000                   # about 170 ms at 48 MHz: ten fields of 60.265 a second
FIELDS_LEAST = 8                               # ten expected; a little slack for where the run starts in a field
USB_STICK_OK = 0                               # core/ch559_usb_stick.h
RETI = 0x32                                    # the 8051's RETI opcode: SDCC's filler for a vector with no handler
VECTOR_SPACING, VECTOR_FIRST = 8, 3            # interrupt n's vector at 8 n + 3 (CH559 datasheet, the vector table)
SFR_IE_EX = 0xE8                               # core/CH559.h IE_EX
# enable bits -> interrupt numbers (core/CH559.h INT_NO_*): IE bits 0-5, then IE_EX bits 0-7
IE_SOURCES = {0: 0, 1: 1, 2: 2, 3: 3, 4: 4, 5: 5}
IE_EX_SOURCES = {0: 6, 1: 7, 2: 8, 3: 9, 4: 10, 5: 11, 6: 12, 7: 13}
ANSWERED = ['_camera_bridge_read', '_camera_bridge_write', '_audio_sd_init', '_audio_sd_enable', '_audio_sd_stream']

def x16(name): a = sym[name]; return mach.xram[a] | mach.xram[a + 1] << 8
def answer(machine):                           # return at once, the result OK in DPL
    machine.pc = machine.pop() << 8; machine.pc |= machine.pop()
    machine.sfr[E.SFR_DPL] = USB_STICK_OK
for name in ANSWERED:
    if name in sym: mach.hooks[sym[name]] = answer

fails = []
mach.pc = 0
waiting = sym['_usb_stick_attached']
mach.run_until(lambda m: m.pc == waiting, BOOT_LIMIT_CYCLES)
# mic_start called as main calls it, from the camera wait: its return lands on the sentinel
saved_pc = mach.pc
mach.push(SENTINEL & 0xFF); mach.push(SENTINEL >> 8)
mach.pc = sym['_mic_start']
mach.run_until(lambda m: m.pc == SENTINEL, BOOT_LIMIT_CYCLES)
mach.pc = saved_pc                                       # back to the camera wait, interrupts running
ie, ie_ex = mach.sfr[E.SFR_IE], mach.sfr[SFR_IE_EX]
for bits, sources, register in ((ie, IE_SOURCES, 'IE'), (ie_ex, IE_EX_SOURCES, 'IE_EX')):
    for bit, number in sources.items():
        if bits >> bit & 1 and mach.code[VECTOR_SPACING * number + VECTOR_FIRST] == RETI:
            fails.append(f"{register} bit {bit} enabled, interrupt {number}'s vector is a bare RETI: no handler")
fields_before, late_before = x16('_tv_ring_fields'), x16('_tv_ring_late_lines')
end = mach.cycles_max + RUN_AFTER_CYCLES
while mach.cycles_max < end: mach.step()
fields, late = (x16('_tv_ring_fields') - fields_before) & 0xFFFF, (x16('_tv_ring_late_lines') - late_before) & 0xFFFF
print(f"{build}: after mic_start, {RUN_AFTER_CYCLES} cycles: {fields} fields, {late} late lines; IE {ie:#04x}, IE_EX {ie_ex:#04x}")
if fields < FIELDS_LEAST: fails.append(f"only {fields} fields after mic_start: the video stopped")
if late: fails.append(f"{late} late lines after mic_start")
for f in fails: print("FAIL:", f)
print("PASS" if not fails else f"FAIL ({len(fails)})")
sys.exit(1 if fails else 0)
