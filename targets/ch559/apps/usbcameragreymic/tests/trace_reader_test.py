#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/usbcameragreymic_read.py's trace decoding and plot, on synthetic records laid out as main.c THE DARK-FRAME TRACE
says: a steady scene, then the sensor halving its exposure (the levels lagging: the level-0 share jumps), then
recovering. Writes the CSV and the PNG to tmp/.     uv run --with matplotlib --with pyusb python3 trace_reader_test.py"""
import os, sys, types
sys.modules.setdefault('usb', types.ModuleType('usb')); sys.modules.setdefault('usb.core', types.ModuleType('usb.core'))
sys.argv = [sys.argv[0]]
here = os.path.dirname(os.path.abspath(__file__))
# the reader imports its neighbours in tools/ (ch559_timing): run as source here, it needs that folder on the path
sys.path.insert(0, os.path.join(here, '..', '..', '..', 'tools'))
source = open(os.path.join(here, '..', '..', '..', 'tools', 'usbcameragreymic_read.py')).read()
exec(compile(source.split('if "--trace-csv" in sys.argv:')[0], 'usbcameragreymic_read.py', 'exec'))
records = bytearray()
fails = 0
for n in range(60):
    dark = 20 <= n < 26
    raw_low, raw_high, low, high = (8, 200, 10, 198) if not dark else (4, 100, 40 - (n - 20) * 4, 180 - (n - 20) * 12)
    zero = 0.10 if not dark else 0.70
    fresh = n % 2 == 0
    reg, value = (n // 2) % 4, (20 + n) if not dark else 5
    b0 = (raw_low >> 2) | (0x40 if n != 30 else 0) | (0x80 if fresh else 0)
    b1 = (raw_high >> 2) | (reg << 6 if fresh else 0)
    records += bytes([b0, b1, low, high, int(zero * 12288) >> 6, value if fresh else 0])
rows = trace_decode(bytes(records), 60, 9.27)
median, dark = trace_dark(rows)
want_dark = list(range(20, 26))
if [r["frame"] for r in dark] != want_dark: fails += 1; print("dark frames", [r["frame"] for r in dark], "want", want_dark)
if rows[30]["whole"] != 0 or rows[29]["whole"] != 1: fails += 1; print("whole flags")
if rows[0]["gap"] != (max(198 - 10, 32) * 171) >> 9 or rows[25]["gap"] != (max((180 - 60) - (40 - 20), 32) * 171) >> 9: fails += 1; print("gap", rows[0]["gap"], rows[25]["gap"])
if rows[2]["aech"] != 22 or rows[2]["gain"] != 20: fails += 1; print("sensor hold", rows[2])
csv = os.path.join(here, '..', '..', '..', 'tmp', 'usbcameragreymic_trace_test.csv'); png = os.path.join(here, '..', '..', '..', 'tmp', 'usbcameragreymic_trace_test.png')
trace_write_csv(rows, csv)
if [ {k: v for k, v in r.items()} for r in trace_read_csv(csv)][5]["raw_high"] != rows[5]["raw_high"]: fails += 1; print("csv")
trace_plot(rows, png)
print(f"plot {png}: {os.path.getsize(png)} bytes")
print("PASS" if not fails else "FAIL"); sys.exit(1 if fails else 0)
