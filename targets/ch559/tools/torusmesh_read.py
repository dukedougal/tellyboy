#!/usr/bin/env python3
# torusmesh_read.py -- read apps/torusmesh's per-field counters and report, per scene, whether the
# producer keeps up with the beam.
#
# WHY THIS EXISTS. Every question about this demo is "is it fast enough", and the only honest answer
# is a count taken on the device: late lines are scanlines the ring had to repeat because the
# producer had not finished, and build frames are poses completed. Both are free-running counters,
# so the reader differences consecutive packets and attributes each difference to the scene that was
# on screen for it -- which is why the scene byte is in the packet at all.
#
# PACKET (apps/torusmesh/main.c report_build, and nowhere else), little-endian:
#   late u16, fields u16, picture_bytes u8, worst_active u8, picture_lines u16,
#   build_frames u16, torus_wires u8,
#   active_at_foot u8  -- wires still active on the last line, which must be zero
#   dropped u16        -- wires the cap turned away since boot; must stay zero
#   active_now u8      -- wires the last painted line carried
#
#   python3 tools/torusmesh_read.py [seconds]     (a Python with pyusb: BUILD.md section 4.1)
import struct, sys, time, usb.core

VENDOR_ID, PRODUCT_ID, ENDPOINT_IN = 0x4348, 0x55E6, 0x82
ENDPOINT_SIZE = 64
READ_TIMEOUT_MS = 2000               # a ceiling only: the read returns when a packet lands
FIELD_RATE_HZ = 60000.0 / 1001.0     # NTSC, the rate core/tv_ring drives the ring at

duration = float(sys.argv[1]) if len(sys.argv) > 1 else 34.0

device = usb.core.find(idVendor=VENDOR_ID, idProduct=PRODUCT_ID)
if device is None:
    sys.exit(f"telemetry device {VENDOR_ID:04x}:{PRODUCT_ID:04x} not found (is apps/torusmesh running?)")
try:
    device.set_configuration()
except usb.core.USBError:
    pass

# scene -> [late lines, fields, build frames, worst active seen, wires seen, faces seen]
totals = {}
seen_standards = set()
previous = None
started = time.time()
while time.time() - started < duration:
    try:
        data = bytes(device.read(ENDPOINT_IN, ENDPOINT_SIZE, timeout=READ_TIMEOUT_MS))
    except usb.core.USBError:
        continue
    late, fields, picture_bytes, worst, lines, builds, wires, standard, at_foot, dropped, \
        outside, active_now = \
        struct.unpack_from("<HHBBHHBBBHHB", data)
    if previous is not None:
        prev_late, prev_fields, prev_builds = previous
        delta_fields = (fields - prev_fields) & 0xFFFF
        if delta_fields:
            bucket = totals.setdefault(0, [0, 0, 0, 0, 0, 0, 0, 0])
            bucket[0] += (late - prev_late) & 0xFFFF
            bucket[1] += delta_fields
            bucket[2] += (builds - prev_builds) & 0xFFFF
            bucket[3] = max(bucket[3], worst)
            bucket[4] = max(bucket[4], wires)
            bucket[5] = max(bucket[5], dropped)
            bucket.append(0) if len(bucket) < 8 else None
            bucket[7] = max(bucket[7], outside)
            seen_standards.add(standard)
            bucket[6] = max(bucket[6], at_foot)
            bucket[7] = max(bucket[7], outside)
            seen_standards.add(standard)
    previous = (late, fields, builds)

print(f"picture {lines} lines x {picture_bytes} bytes   "
      f"standards seen: {', '.join('PAL' if v else 'NTSC' for v in sorted(seen_standards)) or 'none'}")
print(f"{'':>8} {'fields':>7} {'late/field':>11} {'poses/field':>12} {'build fps':>10} "
      f"{'peak demand':>12} {'wires':>6} {'at foot':>8} {'dropped':>8} {'outside':>8}")
for scene in sorted(totals):
    late, fields, builds, worst, wires, dropped, at_foot, outside = totals[scene]
    print(f"{'torus':>8} {fields:>7} {late/fields:>11.2f} "
          f"{builds/fields:>12.3f} {builds/fields*FIELD_RATE_HZ:>10.1f} "
          f"{worst:>12} {wires:>6} {at_foot:>8} {dropped:>8} {outside:>8}")
