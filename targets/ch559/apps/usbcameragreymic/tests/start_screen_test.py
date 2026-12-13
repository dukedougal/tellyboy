#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""THE START SCREEN (camera-audio-g8x2-prod3/prod4, 2026-12-06): the build's main.bin from reset in the CH559 emulator,
with the video running and nothing in USB2. Checked, reading the text row's 32 cells from where status_address points,
as the renderer reads them:
  1. at the start: "PS3 EYE CAMERA PLAYER", centred (as many blank cells each side, or one more on the right when the
     remainder is odd), over a black picture (no test pattern);
  2. two fields before PLAYER_SCREEN_FIELDS have passed: still the player's name (it stays at least 3 s);
  3. two fields after: "NO PS3 EYE CAMERA FOUND", centred: nothing came into USB2 (prod4).
The fields counted are the build's own tv_ring_fields. About 3 s of simulated time: a minute or two here.
    python3 start_screen_test.py BUILD_DIR"""
import glob, re, sys, os
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))
import ch559_emulate as E

build = sys.argv[1]
PLAYER, NO_CAMERA = "PS3 EYE CAMERA PLAYER", "NO PS3 EYE CAMERA FOUND"   # main.c TEXT_PLAYER, TEXT_NO_CAMERA
STATUS_COLUMNS = 32                                    # main.c STATUS_COLUMNS: 256 pixels / 8
PICTURE_BYTES = 96 * 32                                # main.c PICTURE_BYTES: 96 rows of 32 bytes
BLACK = 0x00                                           # main.c PICTURE_BLACK
BOOT_LIMIT_CYCLES = 40_000_000                         # reset to the camera wait took about 8 M cycles (2026-12-06)
FIELD_LIMIT_CYCLES = 2_000_000                         # a field is 796,000 cycles at 48 MHz / 60.265
MARGIN_FIELDS = 2                                      # either side of the minimum
FIRST_GLYPH, LAST_GLYPH = 0x21, 0x7E                   # printable, not blank: a space and glyph 0 both draw blank
# PLAYER_SCREEN_FIELDS as main.c derives it: 3 s of fields at the bit clock over (line bits x field lines), rounded up
_timing = open(glob.glob(build + '/generated/ch559_video_timing.h')[0]).read()
def define(name): return int(re.search(r'#define ' + name + r'\s+(\d+)', _timing).group(1))
SECONDS = 3                                            # main.c PLAYER_SCREEN_SECONDS, the owner's minimum
FIELD_BITS = define('CH559_NTSC_LINE_BITS') * define('CH559_NTSC_FIELD_LINES')
PLAYER_SCREEN_FIELDS = (SECONDS * define('CH559_TIMING_BIT_CLOCK_HZ') + FIELD_BITS - 1) // FIELD_BITS

sym = {}
for rst in glob.glob(build + '/*.rst'):
    for line in open(rst, errors='replace'):
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)::?', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
        m = re.match(r'^\s+([0-9A-F]{6})\s+\d+\s+(_\w+)\s+=\s+0x', line)
        if m: sym.setdefault(m.group(2), int(m.group(1), 16))
mach = E.CH559(open(build + '/main.bin', 'rb').read(), sym)
def x16(name): a = sym[name]; return mach.xram[a] | mach.xram[a + 1] << 8
def row():
    source = x16('_status_address')
    cells = bytes(mach.code[source:source + STATUS_COLUMNS])
    shown = ''.join(chr(c) if FIRST_GLYPH <= c <= LAST_GLYPH or c == ord(' ') else ' ' for c in cells)
    return shown, len(shown) - len(shown.lstrip()), len(shown) - len(shown.rstrip())
fails = []
def expect(label, text):
    shown, left, right = row()
    print(f"{label}: |{shown}| ({left} left, {right} right)")
    if shown.strip() != text: fails.append(f"{label}: the row says '{shown.strip()}', not '{text}'")
    if right - left not in (0, 1): fails.append(f"{label}: not centred, {left} blank cells left and {right} right")
def run_to_field(field):
    while (x16('_tv_ring_fields') - x16('_screen_started')) & 0xFFFF < field:
        start = mach.cycles_max
        seen = x16('_tv_ring_fields')
        while x16('_tv_ring_fields') == seen:
            mach.step()
            if mach.cycles_max - start > FIELD_LIMIT_CYCLES: raise SystemExit(f"no field in {FIELD_LIMIT_CYCLES} cycles")

mach.pc = 0
mach.run_until(lambda m: m.pc == sym['_usb_stick_attached'], BOOT_LIMIT_CYCLES)
expect("at the start", PLAYER)
picture = sym['_picture']
if any(b != BLACK for b in mach.xram[picture:picture + PICTURE_BYTES]): fails.append("the picture is not black at the start")
run_to_field(PLAYER_SCREEN_FIELDS - MARGIN_FIELDS)
expect(f"{PLAYER_SCREEN_FIELDS - MARGIN_FIELDS} fields in", PLAYER)
run_to_field(PLAYER_SCREEN_FIELDS + MARGIN_FIELDS)
expect(f"{PLAYER_SCREEN_FIELDS + MARGIN_FIELDS} fields in, nothing in USB2", NO_CAMERA)
for f in fails: print("FAIL:", f)
print("PASS" if not fails else f"FAIL ({len(fails)})")
sys.exit(1 if fails else 0)
